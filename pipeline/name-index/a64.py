"""A tiny AArch64 decoder for the handful of instructions read around call sites (no disassembler in the images).
Local tooling only."""
import struct


def decode(w, pc):
    if w == 0xD65F03C0:
        return "ret"
    if w >> 26 == 0b100101 or w >> 26 == 0b000101:
        imm = w & 0x3FFFFFF
        imm -= (1 << 26) if imm & 0x2000000 else 0
        return ("bl " if w >> 31 else "b ") + hex(pc + imm * 4)
    if w & 0xFF800000 == 0x91000000 or w & 0xFF800000 == 0xD1000000:
        rd, rn, imm = w & 31, (w >> 5) & 31, (w >> 10) & 0xFFF
        imm <<= 12 if (w >> 22) & 1 else 0
        reg = lambda r: "sp" if r == 31 else f"x{r}"
        return f"{'add' if w & 0x40000000 == 0 else 'sub'} {reg(rd)}, {reg(rn)}, #{imm}"
    if w & 0xFFE0FFE0 == 0xAA0003E0:
        return f"mov x{w & 31}, x{(w >> 16) & 31}"
    if w & 0xFFE0FFE0 == 0x2A0003E0:
        return f"mov w{w & 31}, w{(w >> 16) & 31}"
    if w & 0xFFC00000 == 0xF9400000:
        return f"ldr x{w & 31}, [x{(w >> 5) & 31}, #{((w >> 10) & 0xFFF) * 8}]"
    if w & 0xFFC00000 == 0xF9000000:
        return f"str x{w & 31}, [x{(w >> 5) & 31}, #{((w >> 10) & 0xFFF) * 8}]"
    if w & 0xFFC00000 == 0xB9400000:
        return f"ldr w{w & 31}, [x{(w >> 5) & 31}, #{((w >> 10) & 0xFFF) * 4}]"
    if w & 0x9F000000 == 0x90000000:
        imm = ((w >> 29) & 3) | (((w >> 5) & 0x7FFFF) << 2)
        imm -= (1 << 21) if imm & (1 << 20) else 0
        return f"adrp x{w & 31}, {hex((pc & ~0xFFF) + (imm << 12))}"
    if w & 0xFFFFFC1F == 0xD63F0000:
        return f"blr x{(w >> 5) & 31}"
    if w & 0xFFFFFC1F == 0xD61F0000:
        return f"br x{(w >> 5) & 31}"
    if w & 0x7F800000 == 0x52800000:
        return f"mov{'' if w >> 31 == 0 else ''} {'x' if w >> 31 else 'w'}{w & 31}, #{(w >> 5) & 0xFFFF}"
    return f".word {w:#010x}"


def listing(aot, va, count):
    for k in range(count):
        pc = va + 4 * k
        w = struct.unpack_from("<I", aot.data, aot.offset(pc))[0]
        yield pc, decode(w, pc)
