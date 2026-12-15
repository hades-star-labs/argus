"""Reads NativeAOT's embedded reflection metadata (ReflectionMapBlob.EmbeddedMetadata, section 313 of the RTR header),
the NativeFormat metadata of .NET 11 (dotnet/dotnet 297acf93, src/runtime/src/coreclr/tools/Common/Internal/Metadata/
NativeFormat/NativeFormatReaderGen.cs): scopes, namespaces, types, methods and fields, by name. Local tooling only.

Usage: python3 -I metadata.py <library> [<type full name>]
"""
import struct
import sys

SIGNATURE = 0xDEADDFFD
HANDLE_TYPES = {0x1A: "ConstantStringValue", 0x23: "Field", 0x28: "Method", 0x2F: "NamespaceDefinition",
                0x38: "ScopeDefinition", 0x3A: "TypeDefinition", 0x3D: "TypeReference", 0x3E: "TypeSpecification",
                0x2B: "MethodSignature", 0x24: "FieldSignature", 0x30: "NamespaceReference", 0x36: "QualifiedMethod",
                0x29: "MethodInstantiation", 0x3C: "TypeInstantiationSignature", 0x37: "SZArraySignature",
                0x02: "ByReferenceSignature", 0x32: "PointerSignature", 0x3F: "TypeVariableSignature",
                0x2C: "MethodTypeVariableSignature", 0x01: "ArraySignature"}


class Reader:
    def __init__(self, blob):
        self.b = blob

    def unsigned(self, at):
        b = self.b
        b0 = b[at]
        if b0 & 1 == 0:
            return b0 >> 1, at + 1
        if b0 & 3 == 1:
            return (b0 >> 2) | (b[at + 1] << 6), at + 2
        if b0 & 7 == 3:
            return (b0 >> 3) | (b[at + 1] << 5) | (b[at + 2] << 13), at + 3
        if b0 & 15 == 7:
            return (b0 >> 4) | (b[at + 1] << 4) | (b[at + 2] << 12) | (b[at + 3] << 20), at + 4
        if b0 & 31 == 15:
            return struct.unpack_from("<I", b, at + 1)[0], at + 5
        raise ValueError(f"bad unsigned at {at:#x}")

    def string(self, at):
        n, at = self.unsigned(at)
        return self.b[at:at + n].decode("utf-8"), at + n

    def handle(self, at):
        value, at = self.unsigned(at)
        return value, at

    def handles(self, at):
        count, at = self.unsigned(at)
        items = []
        for _ in range(count):
            value, at = self.unsigned(at)
            items.append(value)
        return items, at

    def bytes_(self, at):
        count, at = self.unsigned(at)
        return self.b[at:at + count], at + count


def offset(handle):
    return handle & 0x01FFFFFF


def kind(handle):
    return HANDLE_TYPES.get(handle >> 25, hex(handle >> 25))


class Metadata:
    def __init__(self, blob):
        self.r = Reader(blob)
        if struct.unpack_from("<I", blob, 0)[0] != SIGNATURE:
            raise ValueError("no metadata signature")
        self.scopes, _ = self.r.handles(4)

    def text(self, handle):
        return self.r.string(offset(handle))[0] if offset(handle) else None

    def scope(self, handle):
        r, at = self.r, offset(handle)
        flags, at = r.unsigned(at)
        name, at = r.handle(at)
        hash_algorithm, at = r.unsigned(at)
        version = []
        for _ in range(4):
            v, at = r.unsigned(at)
            version.append(v)
        _, at = r.bytes_(at)
        culture, at = r.handle(at)
        root, at = r.handle(at)
        return {"name": self.text(name), "version": version, "root": root}

    def namespace(self, handle):
        r, at = self.r, offset(handle)
        parent, at = r.handle(at)
        name, at = r.handle(at)
        types, at = r.handles(at)
        forwarders, at = r.handles(at)
        children, at = r.handles(at)
        return {"name": self.text(name), "types": types, "namespaces": children}

    def type(self, handle):
        r, at = self.r, offset(handle)
        flags, at = r.unsigned(at)
        base, at = r.handle(at)
        namespace, at = r.handle(at)
        name, at = r.handle(at)
        size, at = r.unsigned(at)
        packing, at = r.unsigned(at)
        enclosing, at = r.handle(at)
        nested, at = r.handles(at)
        methods, at = r.handles(at)
        fields, at = r.handles(at)
        return {"flags": flags, "base": base, "name": self.text(name), "size": size, "nested": nested,
                "methods": methods, "fields": fields}

    def method(self, handle):
        r, at = self.r, offset(handle)
        flags, at = r.unsigned(at)
        impl, at = r.unsigned(at)
        name, at = r.handle(at)
        signature, at = r.handle(at)
        return {"flags": flags, "impl": impl, "name": self.text(name), "signature": signature}

    def field(self, handle):
        r, at = self.r, offset(handle)
        flags, at = r.unsigned(at)
        name, at = r.handle(at)
        signature, at = r.handle(at)
        default, at = r.handle(at)
        field_offset, at = r.unsigned(at)
        return {"flags": flags, "name": self.text(name), "signature": signature, "offset": field_offset}

    def all_types(self):
        """(full name, handle) of every type definition, nested ones as Outer+Inner."""
        def walk_type(handle, prefix):
            t = self.type(handle)
            full = prefix + t["name"]
            yield full, handle
            for inner in t["nested"]:
                yield from walk_type(inner, full + "+")

        def walk_namespace(handle, prefix):
            ns = self.namespace(handle)
            here = prefix + (ns["name"] + "." if ns["name"] else "")
            for t in ns["types"]:
                yield from walk_type(t, here)
            for child in ns["namespaces"]:
                yield from walk_namespace(child, here)

        for scope in self.scopes:
            s = self.scope(scope)
            for full, handle in walk_namespace(s["root"], ""):
                yield s["name"], full, handle


if __name__ == "__main__":
    sys.path.insert(0, __import__("os").path.dirname(__file__))
    from aotfile import AotFile
    aot = AotFile(sys.argv[1])
    md = Metadata(aot.blob(313))
    print(len(md.scopes), "scopes:", [md.scope(s)["name"] for s in md.scopes][:40])
    if len(sys.argv) > 2:
        for scope, full, handle in md.all_types():
            if full == sys.argv[2]:
                t = md.type(handle)
                print(scope, full, "size", t["size"], len(t["methods"]), "methods", len(t["fields"]), "fields")
                print(" methods:", [md.method(m)["name"] for m in t["methods"]][:60])
                print(" fields:", [(f["name"], f["offset"]) for f in map(md.field, t["fields"])][:40])


def method_addresses(aot, md):
    """Every method in the stack trace map (section 327, StackTraceMetadata.cs PopulateRvaToTokenMap): a list of
    (owning type handle, name handle, signature handle, code address), the address as a virtual address in the
    library. Hidden entries (StackTraceHidden, compiler stubs) carry the last named method's details and are skipped."""
    start, _, _ = aot.header["sections"][327]
    b = aot.blob(327)
    r = Reader(b)
    count = struct.unpack_from("<i", b, 0)[0]
    at = 4
    owner = name = signature = None
    rows = []
    for _ in range(count):
        command = b[at]
        at += 1
        if command & 0x01:
            owner = struct.unpack_from("<I", b, at)[0]
            at += 4
        if command & 0x02:
            name, at = r.unsigned(at)
        if command & 0x04:
            signature, at = r.unsigned(at)
        if command & 0x08:
            signature, at = r.unsigned(at)
            _, at = r.unsigned(at)
        target = start + at + struct.unpack_from("<i", b, at)[0]
        at += 4
        if not command & 0x10 and owner is not None:
            rows.append((owner, name, signature, target))
    return rows


def hashtable_entries(blob):
    """Every entry of a NativeHashtable at the blob's start (NativeFormatReader.cs): the offset of each entry's value
    tuple. Header byte: bucket count shift << 2 | bucket entry size (0: 1 byte, 1: 2, 2: 4); then bucket count + 1
    offsets; each entry a hash byte then a signed relative offset to its tuple."""
    r = Reader(blob)
    header = blob[0]
    base = 1
    buckets = 1 << (header >> 2)
    size = 1 << (header & 3)
    fmt = {1: "<B", 2: "<H", 4: "<I"}[size]
    table = [struct.unpack_from(fmt, blob, base + size * i)[0] for i in range(buckets + 1)]
    for i in range(buckets):
        at, end = base + table[i], base + table[i + 1]
        while at < end:
            at += 1
            delta_at = at
            delta, at = signed(blob, at)
            yield delta_at + delta


def signed(b, at):
    b0 = b[at]
    def sx(v, bits):
        return v - (1 << bits) if v & (1 << (bits - 1)) else v
    if b0 & 1 == 0:
        return sx(b0 >> 1, 7), at + 1
    if b0 & 3 == 1:
        return sx((b0 >> 2) | (b[at + 1] << 6), 14), at + 2
    if b0 & 7 == 3:
        return sx((b0 >> 3) | (b[at + 1] << 5) | (b[at + 2] << 13), 21), at + 3
    if b0 & 15 == 7:
        return sx((b0 >> 4) | (b[at + 1] << 4) | (b[at + 2] << 12) | (b[at + 3] << 20), 28), at + 4
    return struct.unpack_from("<i", b, at + 1)[0], at + 5


def external(aot, index, section=308):
    """An external reference (CommonFixupsTable): a 4-byte pointer relative to its own place."""
    start, _, _ = aot.header["sections"][section]
    where = start + 4 * index
    return where + struct.unpack_from("<i", aot.data, aot.offset(where))[0]


def invoke_map(aot):
    """Every InvokeMap entry with an entry point: (method metadata offset, flags, owning type index, entry address)."""
    b = aot.blob(306)
    r = Reader(b)
    for at in hashtable_entries(b):
        flags, at = r.unsigned(at)
        method, at = r.unsigned(at)
        owner, at = r.unsigned(at)
        if not flags & 0x20:
            continue
        entry, at = r.unsigned(at)
        yield method, flags, owner, external(aot, entry)


def field_map(aot):
    """Every FieldAccessMap entry (ReflectionFieldMapNode): (field metadata offset, flags, owning type index, offset).
    For an instance field the offset counts from the object's start, past the MethodTable pointer for a class (the
    runtime adds the pointer's size only for value types). Statics: storage class in flags & 3, offset into the
    statics block."""
    b = aot.blob(309)
    r = Reader(b)
    for at in hashtable_entries(b):
        flags, at = r.unsigned(at)
        owner, at = r.unsigned(at)
        field, at = r.unsigned(at)
        storage = flags & 3
        if storage == 0 or flags & 0x20:
            value, at = r.unsigned(at)
            yield field, flags, owner, value
        elif storage == 1:
            cookie, at = r.unsigned(at)
            yield field, flags, owner, ("nongc-static", cookie)
        else:
            cookie, at = r.unsigned(at)
            value, at = r.unsigned(at)
            yield field, flags, owner, ("gc-static" if storage == 2 else "thread-static", cookie, value)


def untyped(value):
    """An untyped Handle as stored in a record: (offset << 7) | handle type, unlike a typed handle, stored as its
    offset alone. Returns (handle type, offset)."""
    return value & 0x7F, value >> 7


def _type_name(md, value, depth=0):
    """An untyped type handle as C#-ish text: TypeDefinition, TypeReference, TypeSpecification and the signatures in
    them."""
    if depth > 12 or not value:
        return "?"
    k, at = untyped(value)
    r = md.r
    if k == 0x3A:  # TypeDefinition: Flags, BaseType, NamespaceDefinition, Name
        return _definition_name(md, at)
    if k == 0x3D:  # TypeReference: ParentNamespaceOrType, TypeName
        parent, at = r.unsigned(at)
        name, at = r.unsigned(at)
        if untyped(parent)[0] in (0x3A, 0x3D):
            return _type_name(md, parent, depth + 1) + "+" + md.text(name)
        ns = _namespace_name(md, parent)
        return (ns + "." if ns else "") + md.text(name)
    if k == 0x3E:  # TypeSpecification: Signature
        return _type_name(md, r.unsigned(at)[0], depth + 1)
    if k == 0x37:  # SZArraySignature: ElementType
        return _type_name(md, r.unsigned(at)[0], depth + 1) + "[]"
    if k == 0x01:  # ArraySignature: ElementType, Rank, ...
        return _type_name(md, r.unsigned(at)[0], depth + 1) + "[,]"
    if k == 0x02:
        return _type_name(md, r.unsigned(at)[0], depth + 1) + "&"
    if k == 0x32:
        return _type_name(md, r.unsigned(at)[0], depth + 1) + "*"
    if k == 0x3C:  # TypeInstantiationSignature: GenericType, GenericTypeArguments
        generic, at = r.unsigned(at)
        arguments, at = r.handles(at)
        return _type_name(md, generic, depth + 1) + "<" + ",".join(_type_name(md, a, depth + 1) for a in arguments) + ">"
    if k == 0x3F:
        return "!" + str(r.unsigned(at)[0])
    if k == 0x2C:
        return "!!" + str(r.unsigned(at)[0])
    return HANDLE_TYPES.get(k, hex(k))


def _definition_name(md, at):
    r = md.r
    _, at = r.unsigned(at)
    _, at = r.unsigned(at)
    namespace, at = r.unsigned(at)
    name, at = r.unsigned(at)
    ns = _namespace_name(md, (namespace << 7) | 0x2F)
    return (ns + "." if ns else "") + md.text(name)


def _namespace_name(md, value):
    parts = []
    while value and untyped(value)[0] in (0x2F, 0x30):
        parent, at = md.r.unsigned(untyped(value)[1])
        name, _ = md.r.unsigned(at)
        text = md.text(name)
        if text:
            parts.append(text)
        value = parent
    return ".".join(reversed(parts))


def signature(md, method_offset):
    """(static, return type, [parameter types]) of a method, from its MethodSignature."""
    m = md.method(method_offset)
    r, at = md.r, m["signature"]
    convention, at = r.unsigned(at)
    _, at = r.unsigned(at)
    returns, at = r.unsigned(at)
    parameters, at = r.handles(at)
    return bool(m["flags"] & 0x10), _type_name(md, returns), [_type_name(md, p) for p in parameters]


def method_names(aot, md):
    """{code address: "Type.Method(params)"} from the InvokeMap (game code) and the stack trace map (framework)."""
    owner = {}
    for _, full, h in md.all_types():
        for m in md.type(h)["methods"]:
            owner[offset(m)] = full
    names = {}
    types = type_map(aot, md)
    for m, _, o, address in invoke_map(aot):
        try:
            _, _, params = signature(md, m)
        except Exception:
            params = ["?"]
        declaring = types.get(external(aot, o), owner.get(m, "?"))
        names.setdefault(address, f"{declaring}.{md.method(m)['name']}({', '.join(params)})")
    for type_handle, name, sig, address in method_addresses(aot, md):
        if untyped_owner := owner_name(md, type_handle):
            names.setdefault(address, f"{untyped_owner}.{md.text(name)}({', '.join(signature_params(md, sig))})")
    return names


def owner_name(md, handle):
    """The stack trace map's owning type, a full 32-bit handle (type << 25 | offset)."""
    k, at = handle >> 25, handle & 0x01FFFFFF
    try:
        return _type_name(md, (at << 7) | k)
    except Exception:
        return None


def signature_params(md, sig):
    """The parameter types of a MethodSignature at offset `sig` (the stack trace map's typed handle)."""
    try:
        r, at = md.r, sig
        _, at = r.unsigned(at)
        _, at = r.unsigned(at)
        _, at = r.unsigned(at)
        parameters, _ = r.handles(at)
        return [_type_name(md, p) for p in parameters]
    except Exception:
        return ["?"]


def type_map(aot, md):
    """{MethodTable address: full type name} from the TypeMap (section 301): each entry an external reference to the
    MethodTable, then the TypeDefinition as a full handle (type << 25 | offset). Nested types as Outer+Inner."""
    full = {offset(h): name for _, name, h in md.all_types()}
    b = aot.blob(301)
    r = Reader(b)
    names = {}
    for at in hashtable_entries(b):
        index, at = r.unsigned(at)
        handle, at = r.unsigned(at)
        names[external(aot, index)] = full.get(handle & 0x01FFFFFF, "?")
    return names
