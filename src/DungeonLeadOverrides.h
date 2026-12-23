/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonLeadOverrides.h
 *
 * The points where this module changes EXISTING mod-playerbots behavior rather than
 * adding something new - can't be done via a plain registry append, but the target methods
 * are `virtual`, so a subclass + a registry-entry OVERWRITE (same creators map, same key,
 * `Add()` applied after the stock registration simply replaces it - see
 * SharedNamedObjectContextList::Add() in NamedObjectContext.h) reaches both without editing
 * mod-playerbots:
 *
 * - "formation" (Value) -> stock FormationValue::Load() doesn't know "leader". Subclass adds
 *   the one case and delegates everything else to the base implementation.
 * - "unknown dungeon" (Trigger) -> stock UnknownDungeonTrigger::IsActive() fires "give leader
 *   in dungeon" (group leadership back to the real master) whenever a group-leading bot is in a
 *   dungeon with a live master, which would undo the session's leadership. Subclass
 *   short-circuits to false while this bot leads a Dungeon Lead session (any state - Starting,
 *   active, Stopping: the session acquires and hands back leadership itself) and defers to the
 *   base implementation otherwise. Followers never lead the group, so the stock action does
 *   nothing for them either way.
 * - "attack anything" (Action) -> the grind strategy's attack of the nearest creature, which opens
 *   a fight with trash that no route row names as a melee charge. Subclass: the session's leader
 *   pulls that creature with the ranged pull of mod-playerbots ("pull my target") where
 *   AiPlayerbot.DungeonLead.OwnRangedPull says so, and attacks as the base does whenever the pull
 *   cannot be made (DungeonPullController::TryOwnRangedPull). Any other bot is the base's alone.
 */

#ifndef MOD_DUNGEONLEAD_OVERRIDES_H
#define MOD_DUNGEONLEAD_OVERRIDES_H

#include "ChooseTargetActions.h"
#include "DungeonLead/DungeonCcOpen.h"
#include "DungeonLead/DungeonFollowerSpacing.h"
#include "DungeonLead/DungeonLeadActions.h"
#include "DungeonLead/DungeonPullController.h"
#include "Formations.h"
#include "LfgTriggers.h"
#include "Playerbots.h"

class DungeonLeadLeaderFormation : public FollowFormation
{
public:
    DungeonLeadLeaderFormation(PlayerbotAI* botAI) : FollowFormation(botAI, "leader") {}

    // While a ranged pull is on the member has a place of its own (DungeonLead::Spacing), and a hunter that lays a trap
    // has the place of its order (DungeonLead::CcOpen::Place): the follow action then walks to the formation's location
    // instead of to the leader.
    std::string const GetTargetName() override
    {
        WorldLocation place(0, 0.f, 0.f, 0.f, 0.f);
        return DungeonLead::CcOpen::Place(botAI, place) || DungeonLead::Spacing::Spot(botAI, place) ? "" : "group leader";
    }

    WorldLocation GetLocation() override
    {
        WorldLocation place(0, 0.f, 0.f, 0.f, 0.f);
        if (DungeonLead::CcOpen::Place(botAI, place))
            return place;
        return DungeonLead::Spacing::Spot(botAI, place) ? place : NullLocation;
    }
};

class DungeonLeadFormationValue : public FormationValue
{
public:
    using FormationValue::FormationValue;

    bool Load(std::string const val) override
    {
        if (val == "leader")
        {
            if (value)
                delete value;

            value = new DungeonLeadLeaderFormation(botAI);
            return true;
        }

        return FormationValue::Load(val);
    }
};

class DungeonLeadAwareUnknownDungeonTrigger : public UnknownDungeonTrigger
{
public:
    using UnknownDungeonTrigger::UnknownDungeonTrigger;

    bool IsActive() override
    {
        if (DungeonLead::HasSession(botAI))
            return false;

        return UnknownDungeonTrigger::IsActive();
    }
};

class DungeonLeadAttackAnythingAction : public AttackAnythingAction
{
public:
    using AttackAnythingAction::AttackAnythingAction;

    // the enemy the leader's walk stopped for goes before the one the grind strategy would choose
    Unit* GetTarget() override
    {
        if (Unit* way = DungeonPullController::WayStopTarget(botAI))
            return way;
        return AttackAnythingAction::GetTarget();
    }

    bool Execute(Event event) override
    {
        Unit* target = GetTarget();
        char const* why = "";
        if (target && DungeonPullController::PrePullHoldsOwnAttack(botAI, target))
            return true;
        if (target && DungeonPullController::TryOwnRangedPull(botAI, target, why))
            return true;
        bool const done = AttackAnythingAction::Execute(event);
        DungeonPullController::NoteOwnAttack(botAI, target, why, done);
        return done;
    }
};

#endif
