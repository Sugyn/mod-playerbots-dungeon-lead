"""Spell ids of C++ creature scripts, read from the core sources.

The server resolves `creature_template.ScriptName` to a class of the same name. The reader finds that
class in the script tree, takes the text of its body (for an old style script the whole
`CreatureScript` class with its AI inside), and collects every spell constant the body names plus the
numeric spell ids passed to a cast call. The constants come from the enums of the file and of the
headers beside it. This is a static reading: a spell named in the body may be cast by an add the
script summons, or only in some phase. Entries read this way carry the source `cpp`, which the table
marks as less certain than a SmartAI row.
"""
import re
from pathlib import Path

CLASS_RE = re.compile(r"\b(?:struct|class)\s+(\w+)\s*(?:final\s*)?:\s*public\b")
CONST_RE = re.compile(r"\b(SPELL_[A-Z0-9_]+|[A-Z][A-Z0-9_]*SPELL[A-Z0-9_]*)\s*=\s*(\d+)\b")
CONST_USE_RE = re.compile(r"\b(SPELL_[A-Z0-9_]+|[A-Z][A-Z0-9_]*SPELL[A-Z0-9_]*)\b")
CAST_LITERAL_RE = re.compile(r"\b(?:DoCast\w*|CastSpell|AddAura|CastCustomSpell)\s*\([^;]*?\b(\d{4,6})\b")
INCLUDE_RE = re.compile(r'#include\s+"([^"]+)"')
IMMUNE_RE = re.compile(r"ApplySpellImmune\s*\(\s*\w+\s*,\s*IMMUNITY_(\w+)\s*,\s*(\w+)")
HEROIC_SUFFIX = re.compile(r"(?:_H|_HEROIC|_HC|_25|_HERO)$")
NORMAL_SUFFIX = re.compile(r"(?:_N|_NORMAL|_NM)$")

MECHANICS = {"CHARM": 1, "DISORIENTED": 2, "DISARM": 3, "DISTRACT": 4, "FEAR": 5, "GRIP": 6, "ROOT": 7, "SLOW_ATTACK": 8,
             "SILENCE": 9, "SLEEP": 10, "SNARE": 11, "STUN": 12, "FREEZE": 13, "KNOCKOUT": 14, "BLEED": 15,
             "BANDAGE": 16, "POLYMORPH": 17, "BANISH": 18, "SHIELD": 19, "SHACKLE": 20, "MOUNT": 21, "INFECTED": 22,
             "TURN": 23, "HORROR": 24, "INVULNERABILITY": 25, "INTERRUPT": 26, "DAZE": 27, "DISCOVERY": 28,
             "IMMUNE_SHIELD": 29, "SAPPED": 30, "ENRAGED": 31}
AURAS = {"MOD_STUN": 12, "MOD_FEAR": 7, "MOD_CONFUSE": 5, "MOD_ROOT": 26, "MOD_CHARM": 6, "MOD_POSSESS": 2,
         "MOD_DECREASE_SPEED": 33, "MOD_SILENCE": 27, "TRANSFORM": 56, "MOD_TAUNT": 11}


class ScriptTree:
    def __init__(self, root):
        self.root = Path(root)
        self.files = sorted(p for p in self.root.rglob("*") if p.suffix in (".cpp", ".h"))
        self._text = {}
        self._classes = None

    def text(self, path):
        if path not in self._text:
            self._text[path] = path.read_text(encoding="utf-8", errors="replace")
        return self._text[path]

    def _index(self):
        self._classes = {}
        for p in self.files:
            if p.suffix != ".cpp":
                continue
            for m in CLASS_RE.finditer(self.text(p)):
                self._classes.setdefault(m.group(1), []).append((p, m.start()))

    def find(self, name):
        """(path, class body text) of script `name`, or None."""
        if self._classes is None:
            self._index()
        for path, start in self._classes.get(name, []):
            text = self.text(path)
            brace = text.find("{", start)
            semi = text.find(";", start)
            if brace < 0 or (0 <= semi < brace):
                continue
            depth, i = 0, brace
            while i < len(text):
                c = text[i]
                if c == "{":
                    depth += 1
                elif c == "}":
                    depth -= 1
                    if depth == 0:
                        return path, text[start:i + 1]
                i += 1
        return None

    def constants(self, path):
        """name -> spell id from the enums of the file and of the headers it includes beside it."""
        out, seen, queue = {}, set(), [path]
        while queue:
            p = queue.pop()
            if p in seen or not p.exists():
                continue
            seen.add(p)
            text = self.text(p)
            for m in CONST_RE.finditer(text):
                out.setdefault(m.group(1), int(m.group(2)))
            for inc in INCLUDE_RE.findall(text):
                for cand in (p.parent / inc, self.root / inc):
                    if cand.exists() and cand.suffix == ".h":
                        queue.append(cand)
                        break
                else:
                    for f in self.files:
                        if f.name == Path(inc).name and f.suffix == ".h":
                            queue.append(f)
                            break
        return out


def read_script(tree, name):
    """{"spells": [(id, variant)], "immune": {...}, "file": relative path} for a ScriptName; None when not found.

    variant is "n" (normal only), "h" (heroic only) or "b" (both)."""
    found = tree.find(name)
    if found is None:
        return None
    path, body = found
    consts = tree.constants(path)
    spells = {}
    for m in CONST_USE_RE.finditer(body):
        const = m.group(1)
        if const in consts:
            variant = "h" if HEROIC_SUFFIX.search(const) else "n" if NORMAL_SUFFIX.search(const) else "b"
            spells[(consts[const], variant)] = const
    for m in CAST_LITERAL_RE.finditer(body):
        spells.setdefault((int(m.group(1)), "b"), "literal")
    immune = {"mechanic": set(), "aura": set(), "school": set(), "effect": set()}
    for kind, what in IMMUNE_RE.findall(body):
        what = what.replace("MECHANIC_", "").replace("SPELL_AURA_", "")
        if kind == "MECHANIC" and what in MECHANICS:
            immune["mechanic"].add(MECHANICS[what])
        elif kind == "STATE" and what in AURAS:
            immune["aura"].add(AURAS[what])
    return {"spells": sorted(spells), "immune": immune, "file": str(path.relative_to(tree.root))}
