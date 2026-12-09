/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonEnemyCasts.h
 *
 * What the enemies cast in a dungeon fight (DungeonLeadKernel::CastNote and the notes there): the spell hooks of the
 * core note the casts of the hostile creatures that fight a session's party - begun, completed, cancelled, a
 * channel cut, an instant cast that went off - and the interrupt spells of the party that cause a cancel; the fight's
 * session writes one `enemy_casts` event when the fight ends. Notes are kept per instance that has a session and
 * dropped with it. Telemetry only, nothing is decided from it. AiPlayerbot.DungeonLead.EnemyCastTelemetry (0 = off).
 */

#ifndef MOD_DUNGEONLEAD_ENEMYCASTS_H
#define MOD_DUNGEONLEAD_ENEMYCASTS_H

#include <cstdint>

class PlayerbotAI;

namespace DungeonLead
{
    // The spell hooks (registered once, from AddDungeonLeadScripts).
    void AddEnemyCastScripts();

    // The session of this leader is in a dungeon instance: its book of notes is kept (idempotent, once per guard
    // pass; a session that is not seen in a dungeon for two minutes is forgotten). World thread.
    void EnemyCastsOpen(PlayerbotAI* botAI);

    // The session ended: its book is dropped. World thread.
    void EnemyCastsClose(uint64_t leaderGuid);

    // A member died: the completed casts shortly before `passTs` that could have killed it (aimed at it or at nobody in
    // particular, a channel until shortly after it ended) are marked. World thread.
    void NoteMemberDeathCasts(uint32_t mapId, uint32_t instanceId, uint64_t memberGuid, uint32_t passTs);

    // The fight ended: writes its `enemy_casts` event and takes its notes. World thread.
    void WriteEnemyCasts(PlayerbotAI* botAI, uint32_t fightId, uint32_t fightStartTs);
}

#endif
