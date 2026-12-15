"""Reads a .NET NativeAOT shared library (the game's libHs.App.Android.so, 6.625.0 build 66253 on): its ELF sections,
its relocations, and the NativeAOT module header (ReadyToRunHeader, signature "RTR") with each section's place.
Local tooling only (tooling/dev); the library is game code and is never published.

Usage: python3 -I aotfile.py <library>      prints the sections of the module header
"""
import struct
import sys

R_AARCH64_RELATIVE = 1027
R_AARCH64_ABS64 = 257
R_AARCH64_GLOB_DAT = 1025

# ReadyToRunSectionType (NativeAOT's range 200 to 299) and ReflectionMapBlob (300 + blob id), from the runtime's
# ModuleHeaders.cs and MetadataBlob.cs.
SECTION_NAMES = {
    201: "GCStaticRegion", 202: "ThreadStaticRegion", 203: "InterfaceDispatchTable", 204: "TypeManagerIndirection",
    205: "EagerCctor", 206: "FrozenObjectRegion", 207: "DehydratedData", 208: "ThreadStaticOffsetRegion",
    210: "ImportAddressTables", 211: "ModuleInitializerList",
    301: "TypeMap", 302: "ArrayMap", 303: "PointerTypeMap", 304: "FunctionPointerTypeMap", 306: "InvokeMap",
    307: "VirtualInvokeMap", 308: "CommonFixupsTable", 309: "FieldAccessMap", 310: "CCtorContextMap",
    311: "ByRefTypeMap", 313: "EmbeddedMetadata", 314: "DefaultConstructorMap",
    315: "UnboxingAndInstantiatingStubMap", 316: "StructMarshallingStubMap", 317: "DelegateMarshallingStubMap",
    318: "GenericVirtualMethodTable", 319: "InterfaceGenericVirtualMethodTable", 321: "TypeTemplateMap",
    322: "GenericMethodsTemplateMap", 323: "DynamicInvokeTemplateData", 324: "BlobIdResourceIndex",
    325: "BlobIdResourceData", 326: "BlobIdStackTraceEmbeddedMetadata", 327: "BlobIdStackTraceMethodRvaToTokenMapping",
    328: "BlobIdStackTraceLineNumbers", 330: "NativeLayoutInfo", 331: "NativeReferences", 332: "GenericsHashtable",
    333: "NativeStatics", 334: "StaticsInfoHashtable", 335: "GenericMethodsHashtable",
    336: "ExactMethodInstantiationsHashtable",
}


class AotFile:
    def __init__(self, path):
        self.path = path
        self.data = open(path, "rb").read()
        d = self.data
        shoff = struct.unpack_from("<Q", d, 0x28)[0]
        shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x3A)
        raw = [struct.unpack_from("<IIQQQQ", d, shoff + i * shentsize) for i in range(shnum)]
        names = raw[shstrndx][4]
        self.sections = {}
        for name, kind, flags, addr, off, size in raw:
            label = d[names + name:d.index(b"\0", names + name)].decode()
            self.sections[label] = (addr, off, size, kind)
        # Pointers the loader fills in: R_AARCH64_RELATIVE carries the target in its addend.
        self.relocated = {}
        addr, off, size, _ = self.sections[".rela.dyn"]
        for i in range(off, off + size, 24):
            where, info, addend = struct.unpack_from("<QQq", d, i)
            if info & 0xFFFFFFFF == R_AARCH64_RELATIVE:
                self.relocated[where] = addend
        self.header = self._find_header()

    def offset(self, vaddr):
        """The file offset of a virtual address, or None for one not in the file (.bss)."""
        for addr, off, size, kind in self.sections.values():
            if addr and addr <= vaddr < addr + size and kind != 8:
                return vaddr - addr + off
        return None

    def vaddr(self, offset):
        for addr, off, size, kind in self.sections.values():
            if addr and off <= offset < off + size and kind != 8:
                return offset - off + addr
        return None

    def pointer(self, vaddr):
        """A pointer-sized slot: the relocation's target when the loader fills it, else the file's value."""
        if vaddr in self.relocated:
            return self.relocated[vaddr]
        return struct.unpack_from("<Q", self.data, self.offset(vaddr))[0]

    def _find_header(self):
        at = self.data.find(b"RTR\0")
        if at < 0 or self.data.find(b"RTR\0", at + 1) >= 0:
            raise ValueError("expected exactly one RTR header")
        _, major, minor, flags, count, entry_size, entry_type = struct.unpack_from("<IHHIHBB", self.data, at)
        base = self.vaddr(at)
        sections = {}
        for k in range(count):
            row = base + 16 + k * entry_size
            ident, row_flags, length = struct.unpack_from("<HHI", self.data, self.offset(row))
            start = self.pointer(row + 8)
            sections[ident] = (start, length, row_flags)
        return {"vaddr": base, "major": major, "minor": minor, "flags": flags, "sections": sections}

    def blob(self, ident):
        start, length, _ = self.header["sections"][ident]
        at = self.offset(start)
        return self.data[at:at + length] if at is not None else None


if __name__ == "__main__":
    aot = AotFile(sys.argv[1])
    h = aot.header
    print(f"RTR header at {h['vaddr']:#x}: version {h['major']}.{h['minor']}, flags {h['flags']:#x}")
    for ident, (start, length, flags) in sorted(h["sections"].items()):
        place = next((n for n, (a, o, s, k) in aot.sections.items() if a and a <= start < a + s), "?")
        print(f"  {ident} {SECTION_NAMES.get(ident, ''):40} {start:#10x} {length:9} bytes in {place}")
