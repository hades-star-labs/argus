"""Function starts (from .eh_frame_hdr's search table) and direct calls (bl) in the library's code, to find methods
the reflection maps leave out by what calls them or what they call. Local tooling only."""
import bisect
import struct


def function_starts(aot):
    """Every function start .eh_frame_hdr lists (its table is sorted)."""
    hdr, _, size, _ = aot.sections[".eh_frame_hdr"]
    b = aot.data
    at = aot.offset(hdr)
    version, ptr_enc, count_enc, table_enc = b[at:at + 4]
    if (version, count_enc, table_enc) != (1, 0x03, 0x3B):
        raise ValueError(f"unexpected .eh_frame_hdr encodings {version} {count_enc:#x} {table_enc:#x}")
    p = at + 4 + 4  # eh_frame_ptr (sdata4, pcrel)
    count = struct.unpack_from("<I", b, p)[0]
    p += 4
    starts = []
    for i in range(count):
        location, _ = struct.unpack_from("<ii", b, p + 8 * i)
        starts.append(hdr + location)
    return starts


class Calls:
    def __init__(self, aot):
        self.aot = aot
        self.starts = function_starts(aot)
        code = aot.sections["__managedcode"]
        text = aot.sections[".text"]
        self.calls = {}  # caller start -> [(site, target)]
        self.callers = {}  # target -> [caller start]
        for section in (text, code):
            start = section[0]
            blob = aot.data[aot.offset(start):aot.offset(start) + section[2] // 4 * 4]
            for i, (w,) in enumerate(struct.iter_unpack("<I", blob)):
                if w >> 26 != 0b100101:
                    continue
                imm = w & 0x3FFFFFF
                if imm & 0x2000000:
                    imm -= 1 << 26
                site = start + 4 * i
                target = site + imm * 4
                caller = self.function_of(site)
                self.calls.setdefault(caller, []).append((site, target))
                self.callers.setdefault(target, []).append(caller)

    def function_of(self, address):
        i = bisect.bisect_right(self.starts, address) - 1
        return self.starts[i] if i >= 0 else None

    def end_of(self, start):
        i = bisect.bisect_right(self.starts, start)
        return self.starts[i] if i < len(self.starts) else start


def address_uses(aot, wanted):
    """Every place code forms one of the `wanted` addresses with adrp + add (or adrp + ldr of it as a pointer cell):
    {address: [site of the add]}."""
    wanted = set(wanted)
    found = {}
    for name in (".text", "__managedcode"):
        start, _, size, _ = aot.sections[name]
        blob = aot.data[aot.offset(start):aot.offset(start) + size // 4 * 4]
        words = [w for (w,) in struct.iter_unpack("<I", blob)]
        for i, w in enumerate(words):
            if w & 0x9F000000 != 0x90000000:
                continue
            pc = start + 4 * i
            imm = ((w >> 29) & 3) | (((w >> 5) & 0x7FFFF) << 2)
            if imm & (1 << 20):
                imm -= 1 << 21
            page = (pc & ~0xFFF) + (imm << 12)
            reg = w & 31
            for j in range(i + 1, min(i + 4, len(words))):
                n = words[j]
                if n & 0xFF800000 == 0x91000000 and (n >> 5) & 31 == reg:  # add xd, xn, #imm
                    target = page + ((n >> 10) & 0xFFF)
                elif n & 0xFFC00000 == 0xF9400000 and (n >> 5) & 31 == reg:  # ldr xt, [xn, #imm*8]
                    target = page + ((n >> 10) & 0xFFF) * 8
                else:
                    continue
                if target in wanted:
                    found.setdefault(target, []).append(start + 4 * j)
                break
    return found
