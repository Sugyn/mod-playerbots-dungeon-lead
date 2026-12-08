"""Builds the creature threat table: one row per creature entry of the route maps.

The pieces, in the order the data flows (docs/threat-table.md has the full description):

  dbc         reads the client DBC files of the server (Spell, SpellCastTimes, SpellDuration, SpellDifficulty, SpellRange)
  spells      what a spell does to a player: heal, crowd control, damage, interruptible
  source      the world database export (creatures, immunities, scripts) and the entry closure
  scripts     spell ids of the C++ boss and encounter scripts, read from the core sources
  telemetry   what the module's own runs say about a creature (member deaths, enemy casts)
  overrides   dungeon facts (override files), one file per dungeon
  classify    the priority class of an entry: the single place of the rule
  emit        the data file and the SQL file
"""
