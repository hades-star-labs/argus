"""Disassembles one function of the library (bounds from .eh_frame_hdr) with the host's llvm-objdump, naming call
targets (InvokeMap, stack trace map, runtime helpers) and MethodTables (from the maps' owning types).
Local tooling only.

Usage: python3 -I dis.py <library> <address or Type.Method> [...]
"""
import os
import pickle
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from aotfile import AotFile  # noqa: E402
from calls import function_starts  # noqa: E402
from metadata import Metadata, external, field_map, invoke_map, method_names, offset  # noqa: E402

HELPERS = {0xCF26DC: "RhpNewFast", 0xCF2824: "RhpNewArray", 0xCF2890: "RhpNewPtrArray", 0xCF3310: "WriteBarrier",
           0xCF32E8: "CheckedWriteBarrier", 0xCF2970: "InterfaceDispatch?", 0xCF2B98: "?helper", 0xCF31C4: "ReversePInvokeEnter?",
           0xCFAD08: "ReversePInvokeEnter", 0xCFAD80: "ReversePInvokeReturn"}


def index(library):
    cache = library + ".names.pickle"
    cache = os.path.join(os.environ.get("TMPDIR", "/tmp"), os.path.basename(cache))
    if os.path.exists(cache) and os.path.getmtime(cache) > max(os.path.getmtime(os.path.join(os.path.dirname(os.path.abspath(__file__)), f)) for f in ("dis.py", "metadata.py", "calls.py", "aotfile.py")):
        return pickle.load(open(cache, "rb"))
    aot = AotFile(library)
    md = Metadata(aot.blob(313))
    names = method_names(aot, md)
    names.update(HELPERS)
    owner = {}
    for _, full, h in md.all_types():
        for m in md.type(h)["methods"]:
            owner[offset(m)] = full
        for f in md.type(h)["fields"]:
            owner[offset(f)] = full
    types = {}
    for m, _, o, _ in invoke_map(aot):
        types.setdefault(external(aot, o), owner.get(m, "?"))
    for f, _, o, _ in field_map(aot):
        types.setdefault(external(aot, o), owner.get(f, "?"))
    starts = function_starts(aot)
    result = (names, types, starts)
    pickle.dump(result, open(cache, "wb"))
    return result


def disassemble(library, start, names, types, starts):
    import bisect
    i = bisect.bisect_right(starts, start)
    end = starts[i] if i < len(starts) else start + 0x400
    out = subprocess.run([os.environ.get("OBJDUMP", "objdump"), "-d", "--no-show-raw-insn", f"--start-address={start:#x}",
                          f"--stop-address={end:#x}", library], capture_output=True, text=True).stdout
    page = {}
    for line in out.splitlines()[6:]:
        line = re.sub(r" <[^>]*>", "", line)
        m = re.match(r"\s*([0-9a-f]+):\s+(\S+)\s*(.*)", line)
        if not m:
            continue
        pc, op, args = int(m.group(1), 16), m.group(2), m.group(3)
        note = ""
        if op in ("bl", "b") and args.startswith("0x"):
            note = names.get(int(args, 16), "")
        elif op == "adrp":
            reg, value = args.split(", ")
            page[reg] = int(value, 16)
        elif op == "add" and args.count(",") == 2:
            d, n, imm = [x.strip() for x in args.split(",")]
            if n in page and imm.startswith("#"):
                value = page[n] + int(imm[1:], 0)
                note = f"= {value:#x} " + (("MT " + types[value]) if value in types else "")
        yield pc, f"{op:6} {args}", note


if __name__ == "__main__":
    library = sys.argv[1]
    names, types, starts = index(library)
    by_name = {v: k for k, v in names.items()}
    for item in sys.argv[2:]:
        if item.startswith("0x"):
            start = int(item, 16)
        else:
            matches = [k for k, v in names.items() if v.startswith(item)]
            if not matches:
                print("no", item)
                continue
            start = matches[0]
        print(f"== {start:#x} {names.get(start, '')}")
        for pc, text, note in disassemble(library, start, names, types, starts):
            print(f"  {pc:x}: {text:40} {note}")
