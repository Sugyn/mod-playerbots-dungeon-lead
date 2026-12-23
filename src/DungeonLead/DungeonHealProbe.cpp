/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// The pass runs from the world thread only (GuardActiveSessions, where no map is updating), so every read of a party
// member and of its AI below is made while no map thread ticks it (more on that below). Each probed bot gets one small listener on its current
// engine, which notes the last action the AI tried; the engine owns it and deletes it with the bot's AI. The note is
// a name, a time and a flag: no allocation beyond the name, no decision.

#include "DungeonHealProbe.h"

#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonRouteMgr.h"
#include "DungeonTelemetryV2.h"
#include "Engine.h"
#include "Group.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Playerbots.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellInfo.h"
#include "Timer.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

// The pass runs from the world thread only (GuardActiveSessions, where no map is updating), so every read of a party
// member and of its AI below is made while no map thread ticks it. The one thing a map thread does is the engine's
// execution hook of a tap (After), which writes the tap's note while a map ticks; the note and the registry that finds
// it are one structure under one mutex. A tap is owned by the engine it listens to and deleted with it, at the latest
// when the bot's AI is destroyed: its destructor takes its own entry out of the registry, so an entry never outlives the
// engine, and the registry itself is never destroyed (a leaked heap object), so it still exists when the last AIs go at
// shutdown, whatever the order of static destruction.

using namespace DungeonLeadKernel;

namespace
{
    struct TapEntry;

    struct Registry
    {
        std::mutex mutex;
        std::unordered_map<uint64, std::vector<TapEntry>> byBot;  // key: the bot's guid
    };

    Registry& Reg()
    {
        static Registry* const registry = new Registry();
        return *registry;
    }

    // What the AI of one bot tried last (written by the engine's execution hook, read by the pass).
    class LastActionTap : public ActionExecutionListener
    {
    public:
        explicit LastActionTap(uint64 botGuid) : _key(botGuid) {}
        ~LastActionTap() override;

        bool Before(Action*, Event) override { return true; }
        bool AllowExecution(Action*, Event) override { return true; }
        bool OverrideResult(Action*, bool executed, Event) override { return executed; }
        void After(Action* action, bool executed, Event) override
        {
            std::lock_guard<std::mutex> lock(Reg().mutex);
            _name = action ? action->getName() : std::string();
            _ts = getMSTime();
            _ok = executed;
            ++_count;
            if (executed)
            {
                _done[_doneNext] = {_name, _ts};
                _doneNext = (_doneNext + 1) % kDoneMax;
            }
        }

        // all of these under Reg().mutex
        std::string _name;
        uint32 _ts = 0;
        bool _ok = false;
        uint32 _count = 0;
        // the last actions that were made, for the record of a first hit (ActionsBeforeHit)
        static constexpr size_t kDoneMax = 24;
        std::array<std::pair<std::string, uint32>, kDoneMax> _done;
        size_t _doneNext = 0;
        uint64 const _key;
    };

    struct TapEntry
    {
        Engine const* engine = nullptr;  // only compared, never used
        LastActionTap* tap = nullptr;    // owned by the engine
    };

    LastActionTap::~LastActionTap()
    {
        Registry& reg = Reg();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = reg.byBot.find(_key);
        if (it == reg.byBot.end())
            return;
        auto& list = it->second;
        list.erase(std::remove_if(list.begin(), list.end(), [this](TapEntry const& e) { return e.tap == this; }), list.end());
        if (list.empty())
            reg.byBot.erase(it);
    }

    // The note of the current engine's tap is there from now on (one per engine, made once).
    void EnsureTap(Player* member, PlayerbotAI* ai)
    {
        Engine* engine = ai->GetCurrentEngine();
        if (!engine)
            return;
        Registry& reg = Reg();
        std::lock_guard<std::mutex> lock(reg.mutex);
        std::vector<TapEntry>& list = reg.byBot[member->GetGUID().GetRawValue()];
        for (TapEntry const& e : list)
            if (e.engine == engine)
                return;
        TapEntry e;
        e.engine = engine;
        e.tap = new LastActionTap(member->GetGUID().GetRawValue());
        engine->AddActionExecutionListener(e.tap);
        list.push_back(e);
    }

    struct TapNote
    {
        bool found = false;
        std::string name;
        uint32 ts = 0;
        bool ok = false;
        uint32 count = 0;
    };

    TapNote NoteOf(Player* member, PlayerbotAI* ai)
    {
        TapNote n;
        Registry& reg = Reg();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = reg.byBot.find(member->GetGUID().GetRawValue());
        if (it == reg.byBot.end())
            return n;
        for (TapEntry const& e : it->second)
            if (e.engine == ai->GetCurrentEngine())
            {
                n.found = true;
                n.name = e.tap->_name;
                n.ts = e.tap->_ts;
                n.ok = e.tap->_ok;
                n.count = e.tap->_count;
                break;
            }
        return n;
    }

    // The AI's own delay before it acts again (PlayerbotAIBase::nextAICheckDelay, protected and with no getter): the
    // bot's AI runs only at 0, and one that sits in an action's delay (a meal of the food cheat holds it up to 20 s) does not.
    struct DelayPeek : PlayerbotAIBase
    {
        static uint32 Of(PlayerbotAIBase const& ai) { return ai.*(&DelayPeek::nextAICheckDelay); }
    };

    char const* EngineName(PlayerbotAI* ai)
    {
        switch (ai->GetState())
        {
            case BOT_STATE_COMBAT:     return "combat";
            case BOT_STATE_NON_COMBAT: return "non_combat";
            case BOT_STATE_DEAD:       return "dead";
            case BOT_STATE_REACTION:   return "reaction";
            default:                   return "other";
        }
    }

    // The heal the class would cast on a member: the first of these that the bot knows.
    char const* HealSpellName(Player* healer, PlayerbotAI* ai)
    {
        static char const* const priest[] = {"greater heal", "flash heal", "heal"};
        static char const* const paladin[] = {"holy light", "flash of light"};
        static char const* const druid[] = {"healing touch", "regrowth"};
        static char const* const shaman[] = {"healing wave", "lesser healing wave"};
        char const* const* list = nullptr;
        size_t n = 0;
        switch (healer->getClass())
        {
            case CLASS_PRIEST:  list = priest;  n = std::size(priest);  break;
            case CLASS_PALADIN: list = paladin; n = std::size(paladin); break;
            case CLASS_DRUID:   list = druid;   n = std::size(druid);   break;
            case CLASS_SHAMAN:  list = shaman;  n = std::size(shaman);  break;
            default: return nullptr;
        }
        for (size_t i = 0; i < n; ++i)
            if (ai->GetAiObjectContext()->GetValue<uint32>("spell id", list[i])->Get())
                return list[i];
        return nullptr;
    }

    uint32 FirstHarmfulDot(Player* member)
    {
        for (AuraType const type : {SPELL_AURA_PERIODIC_DAMAGE, SPELL_AURA_PERIODIC_DAMAGE_PERCENT})
            for (AuraEffect const* effect : member->GetAuraEffectsByType(type))
                if (effect && effect->GetSpellInfo() && !effect->GetSpellInfo()->IsPositive())
                    return effect->GetId();
        return 0;
    }

    uint32 CastingSpell(Player* p)
    {
        if (Spell* s = p->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            return s->GetSpellInfo()->Id;
        if (Spell* s = p->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
            return s->GetSpellInfo()->Id;
        return 0;
    }

    // Health gained since the last probe that read this character: one reading per character and probe, whatever
    // roles it has in the record.
    std::vector<std::pair<Player*, float>> ReadGains(DungeonLeadState& st, std::vector<Player*> const& who)
    {
        std::vector<std::pair<Player*, float>> gains;
        for (Player* p : who)
        {
            if (std::any_of(gains.begin(), gains.end(), [p](auto const& g) { return g.first == p; }))
                continue;
            float const now = p->GetHealthPct();
            float gain = 0.0f;
            auto it = std::find_if(st.healProbeHealth.begin(), st.healProbeHealth.end(),
                                   [p](auto const& e) { return e.first == p->GetGUID(); });
            if (it == st.healProbeHealth.end())
                st.healProbeHealth.emplace_back(p->GetGUID(), now);
            else
            {
                gain = now - it->second;
                it->second = now;
            }
            gains.emplace_back(p, gain);
        }
        return gains;
    }

    // Actions the engine has tried since this run's first note of the bot.
    uint32 TriesThisRun(DungeonLeadState& st, Player* m, uint32 count)
    {
        auto it = std::find_if(st.healProbeTapBase.begin(), st.healProbeTapBase.end(),
                               [m](auto const& e) { return e.first == m->GetGUID(); });
        if (it == st.healProbeTapBase.end())
        {
            st.healProbeTapBase.emplace_back(m->GetGUID(), count);
            return 0;
        }
        if (count < it->second)  // the tap began again
            it->second = 0;
        return count - it->second;
    }

    // What the core and the member's AI say of one party member; `healer` adds what a healer's heal needs. Called for
    // members on the leader's map only.
    std::string MemberJson(DungeonLeadState& st, Player* leader, Player* m, Player* subject, bool healer, float gain)
    {
        PlayerbotAI* ai = GET_PLAYERBOT_AI(m);
        JsonLine j;
        j.Str("name", m->GetName())
            .Str("role", PlayerbotAI::IsTank(m) ? "tank" : PlayerbotAI::IsHeal(m) ? "healer" : "dps")
            .Bool("bot", ai != nullptr)
            .Num("health_pct", m->GetHealthPct())
            .Num("gain_pct", gain)
            .Bool("in_combat", m->IsInCombat())
            .Num("stand", uint32(m->getStandState()))
            .Bool("eating", DungeonPartyState::IsEatingOrDrinking(m))
            .Bool("moving", m->isMoving())
            .Num("casting", CastingSpell(m))
            .Num("dist_leader", m->GetDistance(leader))
            .Num("dot", FirstHarmfulDot(m));
        if (healer)
        {
            j.Num("mana_pct", m->GetPowerPct(POWER_MANA));
            if (subject)
                j.Num("dist_subject", m->GetDistance(subject));
        }
        if (ai)
        {
            JsonLine a;
            a.Str("engine", EngineName(ai))
                .Num("delay_ms", DelayPeek::Of(*ai))
                .Bool("food_cheat", ai->HasCheat(BotCheatMask::food));
            Player* master = ai->GetMaster();
            if (!master)
                a.Str("master", "none");
            else
            {
                a.Str("master", master->GetName());
                if (master->GetMap() == m->GetMap())
                    a.Num("master_stand", uint32(master->getStandState()));
            }
            TapNote const note = NoteOf(m, ai);
            if (note.found)
            {
                if (note.count)
                    a.Str("last_action", note.name).Num("last_age_ms", uint32(GetMSTimeDiffToNow(note.ts))).Bool("last_ok", note.ok);
                a.Num("tries", TriesThisRun(st, m, note.count));
            }
            if (healer && subject)
            {
                // what the healer's own value names to heal, and whether its heal could be cast on the member now
                Unit* const toHeal = ai->GetAiObjectContext()->GetValue<Unit*>("party member to heal")->Get();
                a.Str("to_heal", !toHeal ? "none" : toHeal == subject ? "subject" : toHeal->GetName());
                if (char const* spell = HealSpellName(m, ai))
                {
                    a.Str("heal", spell).Bool("can_cast", ai->CanCastSpell(spell, subject));
                    // the engine asks the action's isUseful and isPossible before it runs it: which of them refuses
                    if (Action* action = ai->GetAiObjectContext()->GetAction(std::string(spell) + " on party"))
                        a.Bool("useful", action->isUseful()).Bool("possible", action->isPossible());
                }
                else
                    a.Str("heal", "none");
            }
            j.Raw("ai", a.Done());
        }
        return j.Done();
    }
}

void DungeonLead::NoteActionsPass(DungeonPartySnapshot const& party)
{
    for (size_t i = 0; i < party.facts.members.size(); ++i)
        if (Player* m = party.Member(int(i)))
            if (PlayerbotAI* ai = GET_PLAYERBOT_AI(m))
                EnsureTap(m, ai);
}

std::string DungeonLead::ActionsBeforeHit(uint64_t botGuid, uint32_t hitMs)
{
    std::vector<std::pair<int32, std::string>> found;  // ms before the hit
    {
        Registry& reg = Reg();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = reg.byBot.find(botGuid);
        if (it == reg.byBot.end())
            return "";
        for (TapEntry const& e : it->second)
            for (auto const& [name, ts] : e.tap->_done)
                if (!name.empty() && IsActionBeforeHit(ts, hitMs))
                    found.emplace_back(int32(hitMs - ts), name);
    }
    std::stable_sort(found.begin(), found.end(), [](auto const& a, auto const& b) { return a.first > b.first; });
    std::string out;
    for (auto const& [ms, name] : found)
        out += (out.empty() ? "" : "|") + name + ":" + std::to_string(ms);
    return out;
}

void DungeonLead::HealProbePass(PlayerbotAI* leaderAI, DungeonLeadState& st, DungeonPartySnapshot const& party)
{
    Player* leader = leaderAI->GetBot();
    int const idx = HealProbeSubject(party.facts);
    Player* subject = party.Member(idx);
    if (idx < 0 || !subject)
    {
        // no spell of low health: the next one counts from its own start
        st.healProbeLowSince = 0;
        st.healProbeSpellWritten = 0;
        return;
    }

    uint32 const now = getMSTime();
    if (!st.healProbeLowSince)
        st.healProbeLowSince = now;

    PartyMemberFacts const& sf = party.facts.members[idx];
    bool const bleeding = IsBleeding(sf);
    uint32 const written = bleeding ? st.healProbeWrittenBleed : st.healProbeWrittenPlain;

    // the healers (alive, on the leader's map, within reach) and the bots that will be asked get their note of the last
    // action in good time
    std::vector<Player*> healers;
    for (size_t i = 0; i < party.facts.members.size(); ++i)
    {
        PartyMemberFacts const& f = party.facts.members[i];
        Player* m = party.Member(int(i));
        if (!m || !f.isHealerRole || !f.alive || !f.sameMap || f.distance > kBleedHealerReachYd)
            continue;
        healers.push_back(m);
        if (written < HealProbeCap(bleeding))
            if (PlayerbotAI* ai = GET_PLAYERBOT_AI(m))
                EnsureTap(m, ai);
    }
    if (written < HealProbeCap(bleeding))
        if (PlayerbotAI* sai = GET_PLAYERBOT_AI(subject))
            EnsureTap(subject, sai);

    uint32 const lowMs = now - st.healProbeLowSince;
    uint32 const sinceLast = st.healProbeLastTs ? GetMSTimeDiffToNow(st.healProbeLastTs) : 0;
    if (!HealProbeDue(lowMs, sinceLast, written, st.healProbeSpellWritten, bleeding))
        return;

    std::vector<Player*> who = healers;
    who.push_back(subject);
    auto const gains = ReadGains(st, who);
    auto gainOf = [&gains](Player* p)
    {
        for (auto const& g : gains)
            if (g.first == p)
                return g.second;
        return 0.0f;
    };

    std::string healerList;
    for (Player* h : healers)
        healerList += (healerList.empty() ? "" : ",") + MemberJson(st, leader, h, subject, true, gainOf(h));

    uint32 const n = bleeding ? ++st.healProbeWrittenBleed : ++st.healProbeWrittenPlain;
    ++st.healProbeSpellWritten;
    st.healProbeLastTs = now;
    RecordEventV2(leaderAI, "heal_probe",
                  JsonLine()
                      .Num("n", n)
                      .Bool("bleed", bleeding)
                      .Num("low_ms", lowMs)
                      .Num("dot_pct_s", sf.dotPctPerSec)
                      .Raw("member", MemberJson(st, leader, subject, subject, false, gainOf(subject)))
                      .Raw("healers", "[" + healerList + "]")
                      .Done());
}
