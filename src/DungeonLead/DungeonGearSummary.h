/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonGearSummary.h
 *
 * What a party member wears, as numbers for the `party_roster` event (docs/telemetry-schema-v2.md).
 * Dependency-free, so tests/ can exercise it; the live side reads the equipped items off the player
 * (DungeonLeadActions.cpp) and hands the plain facts here.
 *
 * Convention:
 *   - the slots that count are the ones of the character sheet's item level: head, neck, shoulders,
 *     back, chest, wrists, hands, waist, legs, feet, two rings, two trinkets, main hand, off hand and
 *     ranged (a wand, a bow, a relic); the shirt and the tabard never count
 *   - the average item level is the sum of the item levels over the counted items divided by the
 *     number of counted items; a two-hand weapon counts twice (it fills the main and the off hand),
 *     so a party of two-hand and dual-wield users is measured alike; an empty slot is left out of
 *     both the sum and the divisor (`items` says how many slots are filled)
 *   - the quality counts are per equipped item (a two-hand weapon once)
 */

#ifndef MOD_DUNGEONLEAD_GEARSUMMARY_H
#define MOD_DUNGEONLEAD_GEARSUMMARY_H

#include <cstddef>
#include <cstdint>

namespace DungeonLeadKernel
{
    constexpr uint8_t kEquipSlotShirt = 3;
    constexpr uint8_t kEquipSlotTabard = 18;
    constexpr uint8_t kEquipSlotsEnd = 19;
    constexpr uint8_t kInvTypeTwoHand = 17;

    struct GearItem
    {
        uint8_t slot = 0;           // equipment slot index of the core (0-18)
        uint32_t itemLevel = 0;
        uint8_t quality = 0;        // 0 poor, 1 common, 2 uncommon, 3 rare, 4 epic, 5 and up above
        uint8_t inventoryType = 0;  // the core's inventory type (17 = two-hand weapon)
    };

    struct GearSummary
    {
        uint32_t items = 0;     // counted items (slots filled, shirt and tabard left out)
        uint32_t weight = 0;    // divisor of the average: items, a two-hand weapon twice
        uint32_t levelSum = 0;
        uint32_t common = 0;    // poor and common
        uint32_t uncommon = 0;
        uint32_t rare = 0;
        uint32_t epic = 0;
        uint32_t higher = 0;    // legendary and up
        double avgItemLevel = 0.0;
    };

    inline bool GearSlotCounts(uint8_t slot) { return slot < kEquipSlotsEnd && slot != kEquipSlotShirt && slot != kEquipSlotTabard; }

    inline GearSummary SummarizeGear(GearItem const* items, std::size_t n)
    {
        GearSummary s;
        for (std::size_t i = 0; i < n; ++i)
        {
            GearItem const& it = items[i];
            if (!GearSlotCounts(it.slot))
                continue;
            uint32_t const w = it.inventoryType == kInvTypeTwoHand ? 2u : 1u;
            ++s.items;
            s.weight += w;
            s.levelSum += it.itemLevel * w;
            if (it.quality <= 1)
                ++s.common;
            else if (it.quality == 2)
                ++s.uncommon;
            else if (it.quality == 3)
                ++s.rare;
            else if (it.quality == 4)
                ++s.epic;
            else
                ++s.higher;
        }
        if (s.weight)
            s.avgItemLevel = double(s.levelSum) / double(s.weight);
        return s;
    }
}

#endif  // MOD_DUNGEONLEAD_GEARSUMMARY_H
