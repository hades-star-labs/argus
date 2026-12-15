"""Looks up methods (code addresses) and fields (offsets, static cells) of the NativeAOT build by name, naming each
map entry by its owning MethodTable (metadata records are shared between types with identical members).
Local tooling only.

Usage: python3 -I resolve.py <library> Type.Member [...]   (Type with + for nested types; Member as a prefix of
"Name(params)" for methods)
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from aotfile import AotFile  # noqa: E402
from metadata import Metadata, external, field_map, type_map  # noqa: E402


class Resolver:
    def __init__(self, library):
        from dis import index
        self.aot = AotFile(library)
        self.md = Metadata(self.aot.blob(313))
        self.names, _, self.starts = index(library)
        self.types = type_map(self.aot, self.md)
        self.mt = {v: k for k, v in self.types.items()}
        self.fields = {}
        for f, flags, o, value in field_map(self.aot):
            declaring = self.types.get(external(self.aot, o), "?")
            self.fields[(declaring, self.md.field(f)["name"])] = (flags, value)

    def methods(self, type_name, member):
        prefix = f"{type_name}.{member}"
        return sorted((a, n) for a, n in self.names.items() if n.startswith(prefix))

    def field(self, type_name, member):
        found = self.fields.get((type_name, member))
        if found is None:
            return None
        flags, value = found
        if flags & 3 == 0:
            return ("instance", value)
        kind, cookie, field_offset = value
        return (kind, external(self.aot, cookie), field_offset)


if __name__ == "__main__":
    r = Resolver(sys.argv[1])
    for item in sys.argv[2:]:
        type_name, _, member = item.rpartition(".")
        if member.startswith("ctor") and type_name.endswith("."):
            type_name, member = type_name[:-1], "." + member
        if not member:
            print(item, "MT", hex(r.mt[type_name]) if type_name in r.mt else "MISSING")
            continue
        f = r.field(type_name, member)
        ms = r.methods(type_name, member)
        print(item, "field", f if f else "", "methods", [(hex(a), n) for a, n in ms][:6] if ms else "")
