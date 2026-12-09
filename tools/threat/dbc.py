"""Reader of the client DBC files of a 3.3.5a server (the files the worldserver loads at start)."""
import struct
from pathlib import Path


class Dbc:
    """A WDBC file: records are read on demand, strings by offset."""

    def __init__(self, path):
        raw = Path(path).read_bytes()
        magic, self.count, self.fields, self.size, _ = struct.unpack("<4sIIII", raw[:20])
        if magic != b"WDBC" or self.size != self.fields * 4:
            raise ValueError(f"{path}: not a 3.3.5a DBC file")
        self._rec = memoryview(raw)[20:20 + self.count * self.size]
        self._str = raw[20 + self.count * self.size:]
        self._fmt = struct.Struct("<" + "I" * self.fields)
        self._ids = None

    def record(self, index):
        return self._fmt.unpack_from(self._rec, index * self.size)

    def records(self):
        for i in range(self.count):
            yield self.record(i)

    def by_id(self, record_id):
        """The record whose first field is `record_id`, or None."""
        if self._ids is None:
            self._ids = {struct.unpack_from("<I", self._rec, i * self.size)[0]: i for i in range(self.count)}
        i = self._ids.get(record_id)
        return None if i is None else self.record(i)

    def string(self, offset):
        end = self._str.index(b"\0", offset)
        return self._str[offset:end].decode("utf-8", "replace")


def signed(v):
    return v - (1 << 32) if v >= 1 << 31 else v


def as_float(v):
    return struct.unpack("<f", struct.pack("<I", v))[0]
