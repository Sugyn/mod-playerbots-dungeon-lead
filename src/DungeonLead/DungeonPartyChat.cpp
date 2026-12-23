/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonPartyChat.h"

#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonPartyState.h"
#include "DungeonRouteMgr.h"
#include "DungeonRunBack.h"
#include "DungeonSimPlayer.h"
#include "DungeonTelemetryV2.h"
#include "Group.h"
#include "ObjectAccessor.h"
#include "Opcodes.h"
#include "Player.h"
#include "Playerbots.h"
#include "Timer.h"
#include "WorldPacket.h"
#include "WorldSession.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

namespace
{
    // A word heard, until the world thread has judged it.
    struct HeardWord
    {
        ObjectGuid sender;
        ObjectGuid group;
        DungeonLeadKernel::ParsedChat word;
    };
    constexpr size_t kHeardMax = 32;
    constexpr size_t kRejectKeysMax = 64;
    std::mutex g_heardMtx;
    std::vector<HeardWord> g_heard;
    std::atomic<size_t> g_heardCount{0};  // the fast path while nothing was said

    // Somebody to read what the party says: a real player in the group, or the simulated player of a
    // validation party (nothing is sent to it, but the line counts as said).
    bool SomebodyToTell(PlayerbotAI* botAI)
    {
        if (!botAI->GetRealPlayersInGroup().empty())
            return true;
        if (Group* group = botAI->GetBot()->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* m = ref->GetSource())
                    if (DungeonLead::IsSimulatedPlayer(m))
                        return true;
        return false;
    }

    std::string NameOf(ObjectGuid guid)
    {
        Player* p = guid ? ObjectAccessor::FindPlayer(guid) : nullptr;
        return p ? p->GetName() : std::string();
    }

    int MasterIndex(DungeonPartySnapshot const& party)
    {
        for (size_t i = 0; i < party.facts.members.size(); ++i)
            if (party.facts.members[i].isMaster)
                return int(i);
        return -1;
    }

    void RecordChat(PlayerbotAI* botAI, DungeonLeadKernel::JsonLine const& line)
    {
        DungeonLead::RecordEventV2(botAI, "player_chat", line.Done());
    }

    // The end of a hold: one event, and a line to the party when it ran out.
    // The line at the bound is for a player who is up again: one who still sits is waited for by the
    // readiness as before, so the party must not say it goes on.
    void EndRest(PlayerbotAI* botAI, DungeonLeadState& st, DungeonLeadKernel::PlayerRestEnd end, float manaPct,
                 bool sitting)
    {
        using DungeonLeadKernel::PlayerRestEnd;
        std::string const who = NameOf(st.masterGuid);
        DungeonLeadKernel::JsonLine line;
        line.Str("phase", "hold_end")
            .Str("who", who)
            .Str("how", DungeonLeadKernel::ToString(end))
            .Num("ms", st.playerRest.totalMs)
            .Num("held_ms", st.playerRest.heldMs)
            .Num("mana_pct", manaPct)
            .Str("state", DungeonLeadKernel::ToString(st.state));
        RecordChat(botAI, line);
        if (end == PlayerRestEnd::Timeout && !sitting && SomebodyToTell(botAI))
            botAI->SayToParty("Dungeon lead: waited long enough for " + (who.empty() ? std::string("you") : who) +
                              " - going on");
    }
}

void DungeonLead::NotePartyChat(Player* sender, uint32_t chatType, uint32_t lang, std::string const& msg, Group* group)
{
    if (!sender || !group || !sDungeonLeadConfig.dungeonLeadPartyChat)
        return;
    if (!DungeonLeadKernel::IsPartyChatType(chatType, lang == LANG_ADDON))
        return;
    DungeonLeadKernel::ParsedChat const word = DungeonLeadKernel::ParseChatWord(msg);
    if (word.kind == DungeonLeadKernel::ChatWord::None)
        return;
    std::lock_guard<std::mutex> lock(g_heardMtx);
    if (g_heard.size() >= kHeardMax)
        return;
    g_heard.push_back({sender->GetGUID(), group->GetGUID(), word});
    g_heardCount = g_heard.size();
}

void DungeonLead::RunPartyChat()
{
    if (!g_heardCount.load(std::memory_order_relaxed))
        return;
    std::vector<HeardWord> heard;
    {
        std::lock_guard<std::mutex> lock(g_heardMtx);
        heard.swap(g_heard);
        g_heardCount = 0;
    }
    using namespace DungeonLeadKernel;
    for (HeardWord const& h : heard)
    {
        Player* sender = ObjectAccessor::FindPlayer(h.sender);
        if (!sender)
            continue;
        for (ObjectGuid const& guid : sDungeonRouteMgr.GetActiveSessionGuids())
        {
            if (!sDungeonRouteMgr.HasState(guid))
                continue;
            DungeonLeadState& st = sDungeonRouteMgr.State(guid);
            if (!IsActive(st.state))
                continue;
            Player* leader = ObjectAccessor::FindPlayer(guid);
            PlayerbotAI* botAI = leader ? GET_PLAYERBOT_AI(leader) : nullptr;
            Group* group = leader ? leader->GetGroup() : nullptr;
            if (!botAI || !group || group->GetGUID() != h.group)
                continue;  // the word was said in another group

            ChatWordFacts f;
            f.word = h.word.kind;
            f.featureOn = sDungeonLeadConfig.dungeonLeadPartyChat;
            f.senderIsBot = DungeonLead::IsBotActor(sender);
            f.sessionHasPlayer = !st.masterGuid.IsEmpty() &&
                                 SessionRequestedByPlayer(true, st.origin == DungeonLeadSessionOrigin::AutoCanary);
            f.senderIsSessionPlayer = f.sessionHasPlayer && st.masterGuid == h.sender;
            f.senderAlive = sender->IsAlive();
            f.holdOn = st.playerRest.on;
            f.buffHoldOn = st.buffUp.armed;
            f.rezHoldOn = DungeonLead::RunBackAnyHeld(st);
            // the party waits for a real player's mana (a healer's or a damage dealer's): `ready` ends that wait
            bool manaWait = false;
            if (h.word.kind == ChatWord::Ready)
            {
                Readiness const wait = EvaluateReadiness(DungeonPartyState::Evaluate(botAI).facts, DungeonPartyState::Policy(),
                                                         ReadyPurpose::Walk);
                manaWait = wait.byPlayer && (wait.status == ReadyStatus::LowHealerMana || wait.status == ReadyStatus::LowDpsMana);
            }
            f.manaWaitOn = manaWait;
            PlayerRestFacts own;
            own.usesMana = sender->GetMaxPower(POWER_MANA) > 0;
            own.manaPct = sender->GetPowerPct(POWER_MANA);
            own.sitting = DungeonPartyState::IsEatingOrDrinking(sender);
            f.alreadyRecovered = PlayerRestRecovered(own);
            ChatWhy const why = DecideChatWord(f);
            bool const accepted = ChatAccepted(why);
            float const mana = own.manaPct;

            uint32 const now = getMSTime();
            if (!accepted)
            {
                // a refused word is recorded at most once a minute for each word and reason
                std::string const key = std::string(h.word.word) + "/" + ToString(why);
                auto it = std::find_if(st.chatRejectTs.begin(), st.chatRejectTs.end(),
                                       [&](auto const& e) { return e.first == key; });
                if (!ChatRejectDue(it != st.chatRejectTs.end(), it != st.chatRejectTs.end() ? getMSTimeDiff(it->second, now) : 0))
                    continue;
                if (it != st.chatRejectTs.end())
                    it->second = now ? now : 1;
                else if (st.chatRejectTs.size() < kRejectKeysMax)
                    st.chatRejectTs.emplace_back(key, now ? now : 1);
            }

            JsonLine word;
            word.Str("phase", "word")
                .Str("word", h.word.word)
                .Str("who", sender->GetName())
                .Bool("accepted", accepted)
                .Str("why", ToString(why))
                .Str("state", ToString(st.state));
            RecordChat(botAI, word);
            if (!accepted || why == ChatWhy::Recovered)
                continue;  // nothing to wait for: no hold, no line

            if (h.word.kind == ChatWord::Release)
            {
                // the dead bots that are held for a resurrection release (RunBackMembers reads the time of the word)
                st.rezReleaseTs = now ? now : 1;
                JsonLine rel;
                rel.Str("phase", "release").Str("who", sender->GetName()).Str("state", ToString(st.state));
                RecordChat(botAI, rel);
                continue;
            }
            if (h.word.kind == ChatWord::Ready)
            {
                // "ready" ends the player's rest hold and the start hold for the party's buffs, whichever is on
                BuffUpPlayerReady(st.buffUp);
                if (manaWait)
                {
                    st.playerManaReady = true;
                    JsonLine ok;
                    ok.Str("phase", "mana_ready").Str("who", sender->GetName()).Num("mana_pct", mana).Str("state", ToString(st.state));
                    RecordChat(botAI, ok);
                }
                if (st.playerRest.on)
                {
                    PlayerRestEnd const end = ReleasePlayerRest(st.playerRest);
                    EndRest(botAI, st, end, mana, own.sitting);
                }
                continue;
            }
            StartPlayerRest(st.playerRest);
            st.partyChatStepTs = now ? now : 1;
            JsonLine start;
            start.Str("phase", "hold_start")
                .Str("word", h.word.word)
                .Str("who", sender->GetName())
                .Num("mana_pct", mana)
                .Bool("uses_mana", sender->GetMaxPower(POWER_MANA) > 0)
                .Bool("sitting", own.sitting)
                .Bool("in_combat", leader->IsInCombat())
                .Str("state", ToString(st.state));
            RecordChat(botAI, start);
            if (TellPlayerRest(st.playerRestTellTs != 0, st.playerRestTellTs ? getMSTimeDiff(st.playerRestTellTs, now) : 0) &&
                SomebodyToTell(botAI))
            {
                st.playerRestTellTs = now ? now : 1;
                botAI->SayToParty("Dungeon lead: waiting for " + sender->GetName() +
                                  " to get their mana back - say ready to go on");
            }
        }
    }
}

void DungeonLead::StepPartyChat(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party)
{
    using namespace DungeonLeadKernel;
    if (!sDungeonLeadConfig.dungeonLeadPartyChat)
    {
        st.playerRest = PlayerRestHold{};
        st.healerDrink = HealerDrinkWait{};
        return;
    }
    uint32 const now = getMSTime();
    uint32 const dt = st.partyChatStepTs ? getMSTimeDiff(st.partyChatStepTs, now) : 0;
    st.partyChatStepTs = now ? now : 1;

    // The player's hold: ends when they are back and standing, at the bound, or when they are gone.
    if (st.playerRest.on)
    {
        int const idx = MasterIndex(party);
        PlayerRestFacts pf;
        pf.partyInCombat = AnyInCombat(party.facts);
        MasterFacts const& master = party.facts.master;
        pf.playerPresent = master.assigned && master.online && master.alive && master.inGroup;
        float mana = 100.0f;
        if (idx >= 0)
        {
            PartyMemberFacts const& m = party.facts.members[idx];
            pf.usesMana = m.usesMana;
            pf.manaPct = mana = m.manaPct;
            pf.sitting = m.sitting;
        }
        PlayerRestEnd const end = StepPlayerRest(st.playerRest, pf, dt);
        if (end != PlayerRestEnd::None)
            EndRest(botAI, st, end, mana, pf.sitting);
    }

    // A bot healer the leader waits for says that it is drinking.
    // Only a member that sits can be the one: without one there is nothing to judge, and the wait ends.
    bool anySits = false;
    for (PartyMemberFacts const& m : party.facts.members)
        anySits = anySits || (!m.isSelf && m.sitting);
    Readiness ready;
    int speaker = -1;
    if (anySits)
    {
        ready = EvaluateReadiness(party.facts, DungeonPartyState::Policy(), ReadyPurpose::Walk);
        speaker = HealerDrinkSpeaker(party.facts, ready.status);
    }
    bool const say = StepHealerDrink(st.healerDrink, speaker >= 0, dt, speaker >= 0 && SomebodyToTell(botAI),
                                     st.healerDrinkTellTs != 0,
                                     st.healerDrinkTellTs ? getMSTimeDiff(st.healerDrinkTellTs, now) : 0);
    if (!say)
        return;
    Player* healer = party.Member(speaker);
    PlayerbotAI* healerAI = healer ? GET_PLAYERBOT_AI(healer) : nullptr;
    if (!healerAI)
        return;
    st.healerDrinkTellTs = now ? now : 1;
    healerAI->SayToParty("Drinking - back in a moment");
    JsonLine line;
    line.Str("phase", "healer_said")
        .Str("who", healer->GetName())
        .Str("cause", ready.status == ReadyStatus::Drinking ? "drinking" : "low_mana")
        .Num("mana_pct", party.facts.members[speaker].manaPct)
        .Str("state", ToString(st.state));
    RecordChat(botAI, line);
}

namespace
{
    // A bot in the water cannot sit down to drink, and the forms in which a druid cannot drink (the
    // same ones the bots' own drink action refuses).
    bool FormBlocksDrinking(Player* p)
    {
        if (p->IsInWater())
            return true;
        if (p->getClass() != CLASS_DRUID)
            return false;
        switch (p->GetShapeshiftForm())
        {
            case FORM_TRAVEL:
            case FORM_AQUA:
            case FORM_FLIGHT:
            case FORM_FLIGHT_EPIC:
            case FORM_BEAR:
            case FORM_DIREBEAR:
            case FORM_CAT:
                return true;
            default:
                return false;
        }
    }
}

void DungeonLead::StepDrinkOrder(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPartySnapshot const& party)
{
    using namespace DungeonLeadKernel;
    Readiness const ready = EvaluateReadiness(party.facts, DungeonPartyState::Policy(), ReadyPurpose::Walk);
    // a damage dealer bot that is held for its mana is told to drink (its wait ends by itself if it cannot)
    if (ready.status != ReadyStatus::LowDpsMana)
        return;
    uint32 const clock = getMSTime();
    uint32 const now = clock ? clock : 1;
    float const dpsPct = DungeonPartyState::Policy().dpsManaPct;
    for (size_t i = 0; i < party.facts.members.size() && i < party.members.size(); ++i)
    {
        Player* member = party.members[i];
        if (!member)
            continue;
        auto const last = st.drinkOrderTs.find(member->GetGUID().GetRawValue());
        bool const ever = last != st.drinkOrderTs.end();
        uint32 const since = ever ? getMSTimeDiff(last->second, now) : 0;
        if (!DpsDrinkOrderDue(ready.status, party.facts.members[i], FormBlocksDrinking(member), dpsPct, ever, since))
            continue;
        PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
        if (!memberAI || !memberAI->GetAiObjectContext())
            continue;
        st.drinkOrderTs[member->GetGUID().GetRawValue()] = now;
        bool const accepted = memberAI->DoSpecificAction("drink", Event(), /*silent*/ true);
        JsonLine line;
        line.Str("who", member->GetName())
            .Num("mana_pct", party.facts.members[i].manaPct)
            .Bool("accepted", accepted)
            .Str("state", ToString(st.state));
        RecordEventV2(botAI, "drink_order", line.Done());
    }
}

bool DungeonLead::SayInPartyChat(Player* speaker, std::string const& text)
{
    if (!speaker || !speaker->IsInWorld() || !speaker->GetGroup() || !speaker->GetSession())
        return false;
    // The packet a client sends for /p: type, language (the faction's own - the core refuses the
    // universal language from a client), the text. The bot's session reads its queue on the world
    // thread and calls the same chat handler a player's session does.
    WorldPacket* packet = new WorldPacket(CMSG_MESSAGECHAT);
    *packet << uint32(CHAT_MSG_PARTY) << uint32(speaker->GetTeamId() == TEAM_ALLIANCE ? LANG_COMMON : LANG_ORCISH) << text;
    speaker->GetSession()->QueuePacket(packet);
    return true;
}
