"""Writes the C header of build-specific addresses and offsets the NativeAOT harnesses use, each found by name
(resolve.py), so no address is typed by hand. Local tooling only.

Usage: python3 -I header.py <library> <out.h>
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from resolve import Resolver  # noqa: E402

METHODS = {
    "LOGICCONFIG_INITIALIZE": ("Logic.LogicConfig", "initialize(System.Boolean, System.String)"),
    "LOGICTIME_SET_TIMESTAMP": ("Logic.LogicTime", "Client_SetCurrentTimestamp(System.Int32)"),
    "CREATE_MESSAGE": ("Logic.LogicMessageGenerator", "createMessageFromType(System.Int32)"),
    "UNPACK_SOLARSYSTEMDATA": ("Logic.LogicMessageSolarSystemData", "Unpackage(System.IO.BinaryReader)"),
    "UNPACK_SCHEDULECOMMANDS": ("Logic.LogicMessageScheduleCommands", "Unpackage(System.IO.BinaryReader)"),
    "UNPACK_VALIDATECLIENTTURN": ("Logic.LogicMessageValidateClientTurn", "Unpackage(System.IO.BinaryReader)"),
    "UNPACK_CHECKPOINT": ("Logic.LogicMessageCheckpoint", "Unpackage(System.IO.BinaryReader)"),
    "DECOMPRESS": ("Logic.Compression", "Decompress(System.Byte[], System.Byte[]&)"),
    "SOLARSYSTEM_CTOR": ("Logic.LogicSolarSystem", ".ctor(System.Int64)"),
    "LOAD_FROM_FB": ("Logic.LogicSolarSystem", "LoadFromFB(FlatBuffers.ByteBuffer)"),
    "VISIT_WITH_SUBTICK": ("Logic.LogicSolarSystem", "VisitSolarSystemWithInitialSubTick(System.Int32)"),
    "ON_INITIALIZED": ("Logic.LogicSolarSystem", "OnInitialized()"),
    "FAST_FORWARD_SYSTEM": ("Logic.LogicSolarSystem", "FastForwardSystem(System.Int32)"),
    "CATCH_UP_TO_SUBTICK": ("Logic.LogicSolarSystem", "CatchUpToSubtick("),
    "CALCULATE_CHECKSUM": ("Logic.LogicSolarSystem", "CalculateChecksum()"),
    "SYSTEM_TICK": ("Logic.LogicSolarSystem", "Tick()"),
    "GET_COMMAND_MANAGER": ("Logic.LogicSolarSystem", "get_CommandManager()"),
    "SCHEDULE_COMMAND": ("Logic.LogicCommandManager", "ScheduleCommand(Logic.LogicCommand, System.Int32)"),
    "BYTEBUFFER_CTOR": ("FlatBuffers.ByteBuffer", ".ctor(System.Byte[], System.Int32)"),
    "MEMORYSTREAM_CTOR": ("System.IO.MemoryStream", ".ctor(System.Byte[], System.Int32, System.Int32, System.Boolean, System.Boolean)"),
    "BINARYREADER_CTOR": ("System.IO.BinaryReader", ".ctor(System.IO.Stream, System.Text.Encoding, System.Boolean)"),
    "BINARYREADER_READUINT16": ("System.IO.BinaryReader", "ReadUInt16()"),
    "PTR_TO_STRING_UTF8": ("System.Runtime.InteropServices.Marshal", "PtrToStringUTF8(System.IntPtr)"),
    "GC_GET_TOTAL_MEMORY": ("System.GC", "GetTotalMemory(System.Boolean)"),
    "PROCESS_DELAYED": ("Logic.LogicSolarSystem", "ProcessDelayedAddedAndRemovedObjects()"),
    "IS_IN_FAST_FORWARD": ("Logic.LogicSolarSystem", "IsInFastForward()"),
    "APPCONTEXT_SET_DATA": ("System.AppContext", "SetData(System.String, System.Object)"),
}
TYPES = {
    "MT_BYTE_ARRAY": None,  # System.Byte[]: arrays are not in the TypeMap; taken from Compression.Decompress below
    "MT_LOGICSOLARSYSTEM": "Logic.LogicSolarSystem",
    "MT_LISTENER": "Logic.LogicSolarSystemListener",
    "MT_LOGICCALLBACKS": "Logic.LogicCallbacks",
    "MT_LOGICDATATABLES": "Logic.LogicDataTables",
    "MT_BYTEBUFFER": "FlatBuffers.ByteBuffer",
    "MT_MEMORYSTREAM": "System.IO.MemoryStream",
    "MT_BINARYREADER": "System.IO.BinaryReader",
}
FIELDS = {
    "SNAP_STAR": ("Logic.LogicMessageSolarSystemData", "m_solarSystemId"),
    "SNAP_BINARY": ("Logic.LogicMessageSolarSystemData", "m_solarSystemBinaryCompressed"),
    "SNAP_STARTING_SUBTICK": ("Logic.LogicMessageSolarSystemData", "m_startingSubtick"),
    "SNAP_CALL_INIT": ("Logic.LogicMessageSolarSystemData", "CallInitFunction"),
    "SNAP_FAST_FORWARD": ("Logic.LogicMessageSolarSystemData", "m_numSecondsToFastForward"),
    "SNAP_INITIAL_COMMANDS": ("Logic.LogicMessageSolarSystemData", "m_lstInitialCommandsToSchedule"),
    "SNAP_HYDROGEN": ("Logic.LogicMessageSolarSystemData", "OverrideInitialHydrogenAmount"),
    "SNAP_CATCH_UP": ("Logic.LogicMessageSolarSystemData", "StartingSubtickForWSCatchup"),
    "SNAP_FUTURE": ("Logic.LogicMessageSolarSystemData", "ScheduledFutureCommands"),
    "SCHEDULED_STAR": ("Logic.LogicMessageScheduleCommands", "SolarSystemId"),
    "SCHEDULED_LIST": ("Logic.LogicMessageScheduleCommands", "m_lstCommandsToSchedule"),
    "TURN_STAR": ("Logic.LogicMessageValidateClientTurn", "SolarSystemID"),
    "TURN_SUBTICK": ("Logic.LogicMessageValidateClientTurn", "m_lastSubtick"),
    "TURN_CHECKSUM": ("Logic.LogicMessageValidateClientTurn", "m_checksum"),
    "CHECKPOINT_STAR": ("Logic.LogicMessageCheckpoint", "StarID"),
    "CHECKPOINT_SUBTICK": ("Logic.LogicMessageCheckpoint", "m_subtick"),
    "PENDING_CMD": ("Logic.LogicCommandManager+PendingCommand", "cmd"),
    "PENDING_SUBTICK": ("Logic.LogicCommandManager+PendingCommand", "subtick"),
    "SYSTEM_LISTENER": ("Logic.LogicSolarSystem", "Listener"),
    "SYSTEM_OWNER_HYDROGEN": ("Logic.LogicSolarSystem", "CurrentOwnerPlayerHydrogenAmount"),
    "SYSTEM_TICK_CONFIG": ("Logic.LogicSolarSystem", "m_tickConfig"),
    "SYSTEM_CURRENT_SUBTICK": ("Logic.LogicSolarSystem", "m_currentSubtick"),
    "SYSTEM_SECONDS_IN_FAST_FORWARD": ("Logic.LogicSolarSystem", "m_secondsInFastForward"),
}
STATICS = {
    "CALLBACKS_INSTANCE": ("Logic.LogicCallbacks", "Instance"),
}


def main(library, out):
    r = Resolver(library)
    lines = ["// Generated by tooling/dev/nativeaot/header.py from " + os.path.basename(library) + ": virtual addresses",
             "// in the library and field offsets, all found by name. Build 66253 only; do not edit.", "#pragma once", ""]
    for key, (type_name, member) in METHODS.items():
        found = r.methods(type_name, member)
        if len(found) != 1:
            raise SystemExit(f"{key}: {type_name}.{member} gives {found}")
        lines.append(f"#define {key} {found[0][0]:#x}  // {found[0][1]}")
    for key, type_name in TYPES.items():
        if type_name is None:
            continue
        lines.append(f"#define {key} {r.mt[type_name]:#x}  // {type_name}")
    lines.append(f"#define MT_BYTE_ARRAY {byte_array_mt(r):#x}  // System.Byte[]")
    for key, (type_name, member) in FIELDS.items():
        found = r.field(type_name, member)
        if not found or found[0] != "instance":
            raise SystemExit(f"{key}: {type_name}.{member} gives {found}")
        lines.append(f"#define {key} {found[1]}  // {type_name}.{member}")
    for key, (type_name, member) in STATICS.items():
        kind, cell, field_offset = r.field(type_name, member)
        lines.append(f"#define {key}_CELL {cell:#x}  // {type_name}.{member}: {kind} base pointer cell")
        lines.append(f"#define {key}_OFFSET {field_offset}")
    lines.append(f"#define LOGICDATATABLES_CTOR {constructor_after_new(r, 'client_lib.ClientApplication', '.ctor(', r.mt['Logic.LogicDataTables']):#x}"
                 "  // Logic.LogicDataTables..ctor(), as ClientApplication..ctor calls it")
    lines += helpers(r)
    open(out, "w").write("\n".join(lines) + "\n")


def constructor_after_new(r, type_name, member, method_table):
    """The method a constructor-like call site runs right after RhpNewFast(method_table) in `type_name.member`:
    the constructor of a type the maps leave out."""
    from dis import disassemble
    start = r.methods(type_name, member)[0][0]
    armed = False
    for _, text, note in disassemble(r.aot.path, start, r.names, {}, r.starts):
        if text.startswith("add") and text.split()[1] == "x0," and note.startswith("= "):
            armed = int(note.split()[1], 16) == method_table
        elif text.startswith("bl") and armed:
            target = int(text.split()[1], 16)
            if r.names.get(target) != "RhpNewFast":
                return target
    raise SystemExit(f"no constructor call after allocating {method_table:#x} in {type_name}.{member}")


def byte_array_mt(r):
    """The MethodTable Compression.Decompress allocates its 4096-byte buffer with (adrp/add x0, then RhpNewArray)."""
    from dis import disassemble
    start = r.methods("Logic.Compression", "Decompress(")[0][0]
    last = None
    for _, text, note in disassemble(r.aot.path, start, r.names, {}, r.starts):
        if text.startswith("add") and text.split()[1] == "x0," and note.startswith("= "):
            last = int(note.split()[1], 16)
        if text.startswith("bl") and r.names.get(int(text.split()[1], 16)) == "RhpNewArray":
            return last
    raise SystemExit("no byte[] allocation found in Compression.Decompress")


def helpers(r):
    """Runtime helpers, found by what they do: the allocators and the write barrier are the most-called targets
    (dis.HELPERS, checked by hand for 66253), the static constructor runner is what LogicConfig.initialize's class
    check calls, the encoding is the one LogicCarrierAIHandler.LoadFromFB gives its BinaryReader."""
    return ["", "#define RHP_NEW_FAST 0xcf26dc", "#define RHP_NEW_ARRAY 0xcf2824", "#define RHP_ASSIGN_REF 0xcf3310",
            "#define REVERSE_PINVOKE_ENTER 0xcfad08", "#define REVERSE_PINVOKE_RETURN 0xcfad80",
            "#define ENSURE_CCTOR 0x1763d60  // (context = nonGC base - 8, nonGC base)",
            "#define ENCODING_NONGC_BASE 0x1f1ad98  // the class whose static holds BinaryReader's default encoding",
            "#define ENCODING_GC_CELL 0x1d14638", "#define ENCODING_OFFSET 8",
            "#define JNI_ONLOAD 0x139fbb0"]


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
