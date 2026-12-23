"""The data file (tab separated, reviewable) and the SQL file (loaded by the worldserver at start)."""
from .classify import CC_KINDS, CLASS_NAMES, FLAG_NAMES
from .table import COLUMNS

UNIT_TABLE = "playerbots_dungeon_threat"
PACK_TABLE = "playerbots_dungeon_threat_pack"
PACK_COLUMNS = ("kind", "map_id", "entries", "kill_order", "cc_plan", "interrupt", "min_units", "holds", "note")

SQL_TYPES = {
    "entry": "INT UNSIGNED NOT NULL", "normal_entry": "INT UNSIGNED NOT NULL", "difficulty": "TINYINT UNSIGNED NOT NULL",
    "modes": "TINYINT UNSIGNED NOT NULL", "name": "VARCHAR(100) NOT NULL", "level_min": "TINYINT UNSIGNED NOT NULL",
    "level_max": "TINYINT UNSIGNED NOT NULL", "rank": "TINYINT UNSIGNED NOT NULL", "ctype": "TINYINT UNSIGNED NOT NULL",
    "family": "TINYINT NOT NULL", "unit_class": "TINYINT UNSIGNED NOT NULL", "uses_mana": "TINYINT UNSIGNED NOT NULL",
    "hp": "INT UNSIGNED NOT NULL", "mana": "INT UNSIGNED NOT NULL", "dps": "FLOAT NOT NULL", "hp_mod": "FLOAT NOT NULL",
    "dmg_mod": "FLOAT NOT NULL", "imm_mech": "BIGINT UNSIGNED NOT NULL", "imm_school": "INT UNSIGNED NOT NULL",
    "imm_dispel": "INT UNSIGNED NOT NULL", "imm_aura": "VARCHAR(255) NOT NULL", "flags_extra": "INT UNSIGNED NOT NULL",
    "flags": "INT UNSIGNED NOT NULL", "prio": "TINYINT UNSIGNED NOT NULL", "weak": "TINYINT UNSIGNED NOT NULL",
    "order_key": "TINYINT UNSIGNED NOT NULL", "cc_mask": "INT UNSIGNED NOT NULL", "cc_mask_raw": "INT UNSIGNED NOT NULL",
    "spells": "VARCHAR(255) NOT NULL", "spell_sources": "VARCHAR(32) NOT NULL", "maps": "VARCHAR(64) NOT NULL",
    "spawns": "INT UNSIGNED NOT NULL",
    "ov_prio": "TINYINT UNSIGNED NULL", "ov_cc": "VARCHAR(64) NOT NULL", "ov_interrupt": "VARCHAR(64) NOT NULL",
    "kick": "VARCHAR(64) NOT NULL", "notes": "VARCHAR(255) NOT NULL",
}
INT_COLUMNS = {c for c, t in SQL_TYPES.items() if "INT" in t and c != "ov_prio"}
FLOAT_COLUMNS = {"dps", "hp_mod", "dmg_mod"}


def header_lines():
    cc = ", ".join(f"{i}={k}" for i, (k, _) in enumerate(CC_KINDS))
    fl = ", ".join(f"{i}={n}" for i, n in enumerate(FLAG_NAMES))
    cl = ", ".join(f"{k}={v}" for k, v in CLASS_NAMES.items())
    return [
        "# Threat table: one row per creature template entry of the route maps, written by tools/gen_threat_table.py.",
        "# Regenerate it, do not edit it. Columns and rules: docs/threat-table.md.",
        f"# prio: {cl}. cc_mask bits: {cc}.",
        f"# flags bits: {fl}.",
        "# spells: spell id and letters (H heals others, h heals self, C crowd control, D big damage, A area, S silence,",
        "# M mana burn, K knockback, I interruptible).",
    ]


def fmt(col, v):
    if v is None:
        return ""
    if col in FLOAT_COLUMNS:
        return ("%g" % v)
    return str(v)


def write_tsv(path, records):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        for line in header_lines():
            f.write(line + "\n")
        f.write("\t".join(COLUMNS) + "\n")
        for r in records:
            f.write("\t".join(fmt(c, r[c]).replace("\t", " ").replace("\n", " ") for c in COLUMNS) + "\n")


def write_packs_tsv(path, packs):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("# Pack and boss plans from the override files of data/threat_overrides, written by tools/gen_threat_table.py.\n")
        f.write("# Regenerate it, do not edit it. kind pack: entries are the pack, kill_order the order (first dies first).\n")
        f.write("# kind boss: entries is the boss, kill_order its adds in the order they die, interrupt the spells to stop.\n")
        f.write("# cc_plan: entry:kind. min_units: the plan applies to a group of at least this many living units (0 = any).\n")
        f.write("# holds: the crowd control holds the group needs, 0 to 2 (-1 = the plan says nothing: the size rule decides).\n")
        f.write("\t".join(PACK_COLUMNS) + "\n")
        for p in packs:
            f.write("\t".join(pack_fields(p)) + "\n")


def pack_fields(p):
    return [p["kind"], str(p["map"]), ",".join(map(str, p["entries"])), ",".join(map(str, p["kill"])),
            ",".join(f"{e}:{k}" for e, k in p["cc"]), ",".join(map(str, p["interrupt"])), str(p.get("min_units", 0)),
            str(p.get("holds", -1)), p["note"].replace("\t", " ")]


def q(s):
    return "'" + str(s).replace("\\", "\\\\").replace("'", "\\'") + "'"


def sql_value(col, v):
    if col == "ov_prio" and v == "":
        return "NULL"
    if col in INT_COLUMNS or col in FLOAT_COLUMNS or col == "ov_prio":
        return str(v if v != "" else 0) if col not in FLOAT_COLUMNS else ("%g" % v)
    return q(v)


def create_unit_table():
    cols = ",\n".join(f"  `{c}` {SQL_TYPES[c]}" for c in COLUMNS)
    return (f"CREATE TABLE `{UNIT_TABLE}` (\n{cols},\n  PRIMARY KEY (`entry`), KEY `normal` (`normal_entry`)\n"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;")


def create_pack_table():
    return (f"CREATE TABLE `{PACK_TABLE}` (\n  `id` INT UNSIGNED NOT NULL AUTO_INCREMENT,\n"
            "  `kind` VARCHAR(8) NOT NULL,\n  `map_id` INT UNSIGNED NOT NULL,\n  `entries` VARCHAR(255) NOT NULL,\n"
            "  `kill_order` VARCHAR(255) NOT NULL,\n  `cc_plan` VARCHAR(255) NOT NULL,\n  `interrupt` VARCHAR(64) NOT NULL,\n"
            "  `min_units` INT UNSIGNED NOT NULL,\n  `holds` TINYINT NOT NULL,\n"
            "  `note` VARCHAR(512) NOT NULL,\n  PRIMARY KEY (`id`), KEY `map` (`map_id`)\n"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;")


def write_sql(path, records, packs):
    unit_lines = ["(" + ",".join(sql_value(c, r[c]) for c in COLUMNS) + ")" for r in records]
    pack_lines = ["(" + ",".join([q(pack_fields(p)[0]), pack_fields(p)[1]] + [q(x) for x in pack_fields(p)[2:6]] +
                                 pack_fields(p)[6:8] + [q(pack_fields(p)[8])]) + ")" for p in packs]
    unit_cols = ",".join(f"`{c}`" for c in COLUMNS)
    pack_cols = ",".join(f"`{c}`" for c in PACK_COLUMNS)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("-- playerbots_dungeon_threat: the threat table (generated by tools/gen_threat_table.py from the data files;\n"
                "-- regenerate it, do not edit it). Both tables are dropped and created again, so the columns are always the\n"
                "-- ones of this file. The worldserver reads them once, when it starts: load this file, then restart it.\n")
        f.write(f"DROP TABLE IF EXISTS `{UNIT_TABLE}`;\n")
        f.write(f"DROP TABLE IF EXISTS `{PACK_TABLE}`;\n")
        f.write(create_unit_table() + "\n")
        f.write(create_pack_table() + "\n")
        if unit_lines:
            f.write(f"INSERT INTO `{UNIT_TABLE}` ({unit_cols}) VALUES\n" + ",\n".join(unit_lines) + ";\n")
        if pack_lines:
            f.write(f"INSERT INTO `{PACK_TABLE}` ({pack_cols}) VALUES\n" + ",\n".join(pack_lines) + ";\n")
