"""The shipped defaults stay in one place: every key the module reads has the same default in the code
(src/DungeonLeadConfig.h), in conf/mod-dungeon-lead.conf.dist (its value and its "Default:" line) and in
docs/configuration.md. A change of a default in one of them without the others fails here."""

import os
import re
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PREFIX = "AiPlayerbot.DungeonLead."


def _read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def _constants():
    """Named constants of the headers (`constexpr <type> kName = <number>;`), by bare name."""
    out = {}
    pat = re.compile(r"constexpr\s+[\w:]+\s+(k\w+)\s*=\s*(-?[0-9.]+)f?\s*;")
    src = os.path.join(ROOT, "src")
    for base, _, files in os.walk(src):
        for name in files:
            if name.endswith(".h"):
                with open(os.path.join(base, name), encoding="utf-8") as f:
                    for m in pat.finditer(f.read()):
                        out.setdefault(m.group(1), m.group(2))
    return out


def _norm(value):
    v = value.strip()
    if v in ("true", "false"):
        return "1" if v == "true" else "0"
    if len(v) >= 2 and v[0] == '"' and v[-1] == '"':
        return v[1:-1]
    if re.fullmatch(r"-?[0-9]+\.[0-9]*f?", v):
        f = float(v.rstrip("f"))
        return str(int(f)) if f == int(f) else repr(f)
    return v


def code_defaults():
    text = _read("src/DungeonLeadConfig.h")
    consts = _constants()
    pat = re.compile(r'(?:Bounded|BoundedFloat|GetOption<[\w:]+>)\(\s*"' + re.escape(PREFIX) +
                     r'(\w+)"\s*,\s*([^,()]+?)\s*[,)]')
    out = {}
    for m in pat.finditer(text):
        raw = m.group(2).strip()
        name = raw.split("::")[-1]
        out[m.group(1)] = _norm(consts.get(name, raw))
    return out


def dist_values():
    text = _read("conf/mod-dungeon-lead.conf.dist")
    values, documented = {}, {}
    current = None
    for line in text.splitlines():
        m = re.match(r"#\s+" + re.escape(PREFIX) + r"(\w+)\s*$", line)
        if m:
            current = m.group(1)
            continue
        m = re.match(r"#\s+Default:\s*(.*?)\s*$", line)
        if m and current:
            documented[current] = m.group(1)
            continue
        m = re.match(re.escape(PREFIX) + r"(\w+)\s*=\s*(.*?)\s*$", line)
        if m:
            values[m.group(1)] = _norm(m.group(2))
    return values, documented


DOC_FILES = ("docs/configuration.md", "docs/testing.md", "docs/scan.md")


def doc_defaults():
    """Default column of the key tables of the docs (the user keys in configuration.md, the test tools in testing.md and
    scan.md). A key may stand in more than one table; each of its rows is checked."""
    out = {}
    for rel in DOC_FILES:
        for line in _read(rel).splitlines():
            m = re.match(r"\|\s*`" + re.escape(PREFIX) + r"(\w+)`\s*\|\s*([^|]*?)\s*\|", line)
            if m:
                out.setdefault(m.group(1), []).append((rel, _norm(m.group(2).strip("` "))))
    return out


class ConfDefaults(unittest.TestCase):
    def test_every_read_key_is_shipped_with_the_code_default(self):
        code = code_defaults()
        values, _ = dist_values()
        self.assertGreater(len(code), 100)
        missing = sorted(k for k in code if k not in values)
        self.assertEqual(missing, [], "keys the code reads but .conf.dist does not ship")
        drift = sorted((k, code[k], values[k]) for k in code if values[k] != code[k])
        self.assertEqual(drift, [], "(key, code default, .conf.dist value)")

    def test_no_shipped_key_the_code_does_not_read(self):
        code = code_defaults()
        values, _ = dist_values()
        self.assertEqual(sorted(k for k in values if k not in code), [])

    def test_the_default_lines_of_the_dist_file(self):
        values, documented = dist_values()
        drift = sorted((k, documented[k], values[k]) for k in values
                       if k in documented and _norm(documented[k].split()[0] if documented[k] else '""') != values[k]
                       and not (values[k] == "" and documented[k] in ('""', "(empty)", "empty")))
        self.assertEqual(drift, [], "(key, Default: line, value)")

    def test_the_configuration_doc(self):
        values, _ = dist_values()
        docs = doc_defaults()
        self.assertEqual(sorted(k for k in values if k not in docs), [], "keys in no key table of " + ", ".join(DOC_FILES))
        self.assertEqual(sorted(k for k in docs if k not in values), [], "documented keys that are not shipped")
        drift = sorted((k, rel, d, values[k]) for k in values for rel, d in docs[k] if d != values[k])
        self.assertEqual(drift, [], "(key, doc, docs default, .conf.dist value)")


if __name__ == "__main__":
    unittest.main()
