"""Reading raw schema v2 telemetry (docs/telemetry-schema-v2.md).

Raw files are evidence: this module only reads them. Unknown schema versions are an error, never
guessed at.
"""
import gzip
import io
import json
import os
import re

SUPPORTED_SCHEMA = 2


class SchemaError(Exception):
    pass


def parts(path):
    """The files that hold a log, oldest first: PATH.2, PATH.1, PATH. The module renames a file that
    reached its limit (`LogMaxFileMB`), so a run can begin in one file and end in the next. In a
    copy of the files a renamed one may be compressed (PATH.2.gz)."""
    folder, name = os.path.split(path)
    pat = re.compile(re.escape(name) + r"\.([1-9][0-9]?)(\.gz)?$")
    old = {}
    for f in os.listdir(folder or "."):
        m = pat.match(f)
        if not m:
            continue
        n = int(m.group(1))
        if n in old:
            raise SchemaError(f"{path}.{n} is there plain and compressed: keep the one that belongs to this log")
        old[n] = os.path.join(folder, f)
    out = [old[n] for n in sorted(old, reverse=True)]
    if os.path.exists(path) or not out:
        out.append(path)
    return out


def open_parts(path, newline=None, errors=None):
    """The files of a log, open for reading as text, oldest first: [(name, file)]. The server may rename them at
    any moment: they are all opened before the first is read, and again if the names moved meanwhile."""
    for _ in range(20):
        names, files = parts(path), []
        try:
            for name in names:
                files.append(gzip.open(name, "rb") if name.endswith(".gz") else open(name, "rb"))
            if parts(path) == names and all(os.path.samestat(os.fstat(f.fileno()), os.stat(n))
                                            for n, f in zip(names, files)):
                return [(n, io.TextIOWrapper(f, encoding="utf-8", newline=newline, errors=errors))
                        for n, f in zip(names, files)]
        except FileNotFoundError:
            if not os.path.exists(path) and len(names) == 1:
                raise
        for f in files:
            f.close()
    raise SchemaError(f"{path}: the files are renamed faster than they can be opened")


def lines(path):
    """(file, line number, line) of a log over all its files."""
    files = open_parts(path)
    try:
        for name, f in files:
            for lineno, line in enumerate(f, 1):
                yield name, lineno, line
    finally:
        for _, f in files:
            f.close()


def load_events(path, run_id=None):
    """Events of one run (or all runs), in canonical order: run, then event_seq."""
    events = []
    for part, lineno, line in lines(path):
        line = line.strip()
        if not line:
            continue
        try:
            ev = json.loads(line)
        except json.JSONDecodeError as e:
            raise SchemaError(f"{part}:{lineno}: not JSON ({e})") from None
        version = ev.get("schema_version")
        if version != SUPPORTED_SCHEMA:
            raise SchemaError(f"{part}:{lineno}: schema_version {version!r}, this tool reads {SUPPORTED_SCHEMA}")
        if ev.get("event_type") == "telemetry_dropped":
            # written by the flush, belongs to no run - kept for every run as an integrity fact
            ev.setdefault("run_id", None)
            events.append(ev)
            continue
        if run_id is not None and ev.get("run_id") != str(run_id):
            continue
        events.append(ev)
    dropped = [e for e in events if e.get("event_type") == "telemetry_dropped"]
    run_events = [e for e in events if e.get("event_type") != "telemetry_dropped"]
    run_events.sort(key=lambda e: (e["run_id"], e["event_seq"]))
    _validate_lineage(run_events)
    return run_events, dropped


def _validate_lineage(run_events):
    """Flag duplicate/out-of-order telemetry lineage rather than silently accepting it - a
    producer bug (or a corrupted/concatenated file) replaying as a clean timeline would be a worse
    failure than refusing to replay it at all. Checked per run_id: event_seq must be strictly
    increasing (no duplicates/repeats) and run_ms must never go backwards within a run - both
    invariants the producer (DungeonLeadActions.cpp's event envelope) is supposed to guarantee."""
    last_seq_by_run = {}
    last_ms_by_run = {}
    for e in run_events:  # already sorted by (run_id, event_seq)
        run_id = e["run_id"]
        seq = e["event_seq"]
        ms = e.get("run_ms")
        last_seq = last_seq_by_run.get(run_id)
        if last_seq is not None and seq == last_seq:
            raise SchemaError(f"run {run_id}: duplicate event_seq {seq}")
        last_ms = last_ms_by_run.get(run_id)
        if last_ms is not None and ms is not None and ms < last_ms:
            raise SchemaError(f"run {run_id}: run_ms went backwards ({last_ms} -> {ms}) at event_seq {seq}")
        last_seq_by_run[run_id] = seq
        if ms is not None:
            last_ms_by_run[run_id] = ms


def run_ids(path):
    """Run ids in the file, in order of first appearance."""
    seen = []
    for _, _, line in lines(path):
        line = line.strip()
        if not line:
            continue
        rid = json.loads(line).get("run_id")
        if rid and rid not in seen:
            seen.append(rid)
    return seen


def load_campaigns(path):
    records = []
    for part, lineno, line in lines(path):
        line = line.strip()
        if not line:
            continue
        rec = json.loads(line)
        if rec.get("schema_version") != SUPPORTED_SCHEMA:
            raise SchemaError(f"{part}:{lineno}: schema_version {rec.get('schema_version')!r}")
        records.append(rec)
    return records
