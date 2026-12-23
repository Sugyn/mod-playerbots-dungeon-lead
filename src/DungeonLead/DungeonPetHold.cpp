/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// The owner's own tick (a map thread) reads and sets the pet's stance; the saved stance is data under a lock. The
// world thread's pass writes the records. A session's end (Forget) is the world thread, which does not run while the
// maps update.

#include "DungeonPetHold.h"

#include "CharmInfo.h"
#include "DungeonCcHold.h"
#include "DungeonCcOpen.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonTelemetryV2.h"
#include "Group.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Pet.h"
#include "Player.h"
#include "Playerbots.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <vector>

using namespace DungeonLeadKernel;

namespace
{
    struct Saved
    {
        uint64 pet = 0;
        ReactStates react = REACT_DEFENSIVE;
        ReactStates playerReact = REACT_DEFENSIVE;
    };

    std::mutex g_mtx;
    std::atomic<uint32> g_saved_count{0};
    std::unordered_map<uint64, Saved> g_saved;                         // by owner (the pet it was kept for may be called again)
    std::unordered_map<uint64, uint64> g_lastPet;                      // by owner: the pet seen last
    std::vector<std::pair<uint64, std::string>> g_events;             // leader, JSON

    void Queue(uint64 leaderKey, std::string json)
    {
        // the caller holds g_mtx
        g_events.push_back({leaderKey, std::move(json)});
        if (g_events.size() > 64)
            g_events.erase(g_events.begin());
    }

    Pet* PetOf(Player* bot)
    {
        if (!PetHoldClass(bot->getClass()))
            return nullptr;
        Pet* pet = bot->GetPet();
        return pet && pet->IsAlive() && pet->GetCharmInfo() ? pet : nullptr;
    }

    bool Fighting(Player* bot, Pet* pet)
    {
        if (bot->IsInCombat() || pet->IsInCombat())
            return true;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* m = ref->GetSource())
                    if (m->IsAlive() && m->GetMap() == bot->GetMap() && m->IsInCombat())
                        return true;
        return false;
    }

    bool Held(Player* bot, Unit* victim)
    {
        if (victim->HasBreakableByDamageCrowdControlAura())
            return true;
        Group* group = bot->GetGroup();
        if (!group)
            return false;
        // the units with a hold on them or a hold being cast at (not a free unit that is only ordered)
        std::vector<uint64_t> held;
        PlayerbotAI* ai = GET_PLAYERBOT_AI(bot);
        if (ai)
            DungeonLead::CcHold::AppendHeld(ai, held);
        return std::find(held.begin(), held.end(), victim->GetGUID().GetRawValue()) != held.end();
    }

    PetHoldFacts FactsOf(Player* bot, Pet* pet)
    {
        PetHoldFacts f;
        f.fighting = Fighting(bot, pet);
        f.petPassive = pet->GetReactState() == REACT_PASSIVE;
        f.orderLive = DungeonLead::CcOpen::TrapOrderLive(bot);
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            auto const it = g_saved.find(bot->GetGUID().GetRawValue());
            f.weHold = it != g_saved.end();
            auto const last = g_lastPet.find(bot->GetGUID().GetRawValue());
            f.petRecreated = last != g_lastPet.end() && last->second != pet->GetGUID().GetRawValue() && f.petPassive && !f.weHold;
        }
        Unit* victim = pet->GetVictim();
        f.petHasVictim = victim != nullptr;
        f.victimHeld = victim && f.fighting && Held(bot, victim);
        return f;
    }

    bool Covered(Player* bot)
    {
        Map* map = bot->GetMap();
        return map && CcOpenCovers(sDungeonLeadConfig.dungeonLeadPetHold, map->IsHeroic());
    }

    // The stance goes back on the owner's pet, which may be a new one: it is the owner's stance that was kept.
    void PutBack(Player* owner, Pet* pet, Saved const& saved)
    {
        if (!pet)
            return;
        pet->SetReactState(saved.react);
        if (CharmInfo* ci = pet->GetCharmInfo())
            ci->SetPlayerReactState(saved.playerReact);
    }

    void Remember(Player* owner, Pet* pet)
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        g_lastPet[owner->GetGUID().GetRawValue()] = pet->GetGUID().GetRawValue();
        if (g_lastPet.size() > 256)
            g_lastPet.clear();
    }

    char const* StepName(PetHoldStep s)
    {
        switch (s)
        {
            case PetHoldStep::Hold: return "hold";
            case PetHoldStep::Restore: return "restore";
            case PetHoldStep::Release: return "release";
            case PetHoldStep::Default: return "default";
            default: return "none";
        }
    }
}

namespace DungeonLead::PetHold
{
    bool Useful(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        if (!bot->IsAlive() || (!Covered(bot) && !DungeonLead::CcOpen::TrapOrderLive(bot)))
        {
            // a stance that was held and the owner dead or the setting off: put back from the next Step
            return g_saved_count.load() && PetHoldClass(bot->getClass());
        }
        Pet* pet = PetOf(bot);
        if (!pet)
            return false;
        PetHoldStep const step = DecidePetHold(FactsOf(bot, pet));
        if (step == PetHoldStep::None)
            Remember(bot, pet);
        return step != PetHoldStep::None;
    }

    bool Step(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        uint64 const key = bot->GetGUID().GetRawValue();
        Pet* pet = PetOf(bot);
        Group* group = bot->GetGroup();
        uint64 const leaderKey = group ? group->GetLeaderGUID().GetRawValue() : key;
        // the pet hold's own setting covers the pet always; a trap order covers it for its time (with the setting off the
        // stance goes back the moment the order is done, fight or not)
        if ((!Covered(bot) && !DungeonLead::CcOpen::TrapOrderLive(bot)) || !bot->IsAlive())
        {
            Forget(bot);
            return false;
        }
        // no pet now (called away, dead): the stance kept for the owner stays for the pet that comes back
        if (!pet)
            return false;
        PetHoldFacts const f = FactsOf(bot, pet);
        PetHoldStep const step = DecidePetHold(f);
        Remember(bot, pet);
        if (step == PetHoldStep::None)
            return false;
        std::string const petName = pet->GetName();
        std::string victimName = pet->GetVictim() ? pet->GetVictim()->GetName() : "";
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            if (step == PetHoldStep::Hold)
            {
                auto it = g_saved.find(key);
                if (it == g_saved.end() || it->second.pet != pet->GetGUID().GetRawValue())
                {
                    Saved s;
                    s.pet = pet->GetGUID().GetRawValue();
                    s.react = pet->GetReactState();
                    s.playerReact = pet->GetCharmInfo()->GetPlayerReactState();
                    g_saved[key] = s;
                }
                else if (!f.petPassive)
                {
                    // the class AI set a stance meanwhile (a new pet): that is what is put back
                    it->second.react = pet->GetReactState();
                    it->second.playerReact = pet->GetCharmInfo()->GetPlayerReactState();
                }
                g_saved_count = uint32(g_saved.size());
            }
            else if (step == PetHoldStep::Restore)
            {
                auto it = g_saved.find(key);
                if (it != g_saved.end())
                {
                    PutBack(bot, pet, it->second);
                    g_saved.erase(it);
                    g_saved_count = uint32(g_saved.size());
                }
            }
            if (step != PetHoldStep::Release || !victimName.empty())
                Queue(leaderKey, JsonLine()
                                     .Str("step", StepName(step))
                                     .Str("owner", bot->GetName())
                                     .Str("pet", petName)
                                     .Str("victim", victimName)
                                     .Done());
        }
        if (step == PetHoldStep::Hold)
        {
            pet->SetReactState(REACT_PASSIVE);
            pet->GetCharmInfo()->SetPlayerReactState(REACT_PASSIVE);
        }
        if (step == PetHoldStep::Default)
        {
            pet->SetReactState(REACT_DEFENSIVE);
            pet->GetCharmInfo()->SetPlayerReactState(REACT_DEFENSIVE);
        }
        if (step == PetHoldStep::Hold || step == PetHoldStep::Release)
            if (f.petHasVictim || step == PetHoldStep::Release)
                botAI->PetFollow();
        return true;
    }

    void Forget(Player* owner)
    {
        if (!owner || !g_saved_count.load())
            return;
        // no pet to put it back on (called away): the stance stays kept for the pet that comes back
        Pet* const pet = owner->GetPet();
        if (!pet || !pet->GetCharmInfo())  // a dead pet gets its stance back as well (it comes back with it after Revive Pet)
            return;
        Saved saved;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            auto it = g_saved.find(owner->GetGUID().GetRawValue());
            if (it == g_saved.end())
                return;
            saved = it->second;
            g_saved.erase(it);
            g_saved_count = uint32(g_saved.size());
        }
        PutBack(owner, pet, saved);
    }

    void Pass(PlayerbotAI* leaderAI)
    {
        uint64 const leaderKey = leaderAI->GetBot()->GetGUID().GetRawValue();
        std::vector<std::string> mine;
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            for (auto it = g_events.begin(); it != g_events.end();)
                if (it->first == leaderKey)
                {
                    mine.push_back(it->second);
                    it = g_events.erase(it);
                }
                else
                    ++it;
        }
        for (std::string const& line : mine)
            DungeonLead::RecordEventV2(leaderAI, "pet_hold", line);
    }
}

std::vector<NextAction> DungeonLeadPetStrategy::getDefaultActions()
{
    // above the class AI's own pet actions, below the crowd control and the emergency actions
    return {NextAction("dungeon lead pet hold", 42.0f)};
}

bool DungeonLeadPetAction::isUseful()
{
    return DungeonLead::PetHold::Useful(botAI);
}

bool DungeonLeadPetAction::Execute(Event /*event*/)
{
    return DungeonLead::PetHold::Step(botAI);
}
