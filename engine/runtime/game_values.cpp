// The runtime layer's values: strings, arrays, lists, readers and packages (game.hpp).
#include "game_internal.hpp"

namespace hades::game {

// ---- Values ---------------------------------------------------------------------------------------------------------

namespace {
const ClassName ObjectClass{"mscorlib", "System", "Object"};
const ClassName StringClass{"mscorlib", "System", "String"};
}  // namespace

String *NewString(std::string_view text) {
    // UTF-8 to UTF-16, into a string the allocator makes as it makes arrays (the length, then the characters).
    std::u16string wide;
    for (size_t i = 0; i < text.size();) {
        auto c = (unsigned char)text[i];
        uint32_t code = c;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra) code = c & (0x3F >> extra);
        for (int k = 1; k <= extra && i + k < text.size(); k++) code = (code << 6) | (text[i + k] & 0x3F);
        i += 1 + extra;
        if (code >= 0x10000) {
            code -= 0x10000;
            wide += (char16_t)(0xD800 + (code >> 10));
            wide += (char16_t)(0xDC00 + (code & 0x3FF));
        } else {
            wide += (char16_t)code;
        }
    }
    Entered inside;
    // RhNewString, not RhpNewArray: a string's size is not an array's (index.py).
    auto *made =
        At<String *(*)(ClassInfo *, intptr_t)>(Helper("RhNewString"))(StringClass.Info(), (intptr_t)wide.size());
    if (!made) throw LayerError("could not make a string");
    std::memcpy(made->chars, wide.data(), wide.size() * sizeof(char16_t));
    return made;
}

std::string Text(String *text) {
    if (!text) return {};
    std::string out;
    for (int i = 0; i < text->length; i++) {
        uint32_t c = text->chars[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < text->length) {
            uint32_t low = text->chars[i + 1];
            if (low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                i++;
            }
        }
        if (c < 0x80) {
            out += (char)c;
        } else if (c < 0x800) {
            out += (char)(0xC0 | (c >> 6));
            out += (char)(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += (char)(0xE0 | (c >> 12));
            out += (char)(0x80 | ((c >> 6) & 0x3F));
            out += (char)(0x80 | (c & 0x3F));
        } else {
            out += (char)(0xF0 | (c >> 18));
            out += (char)(0x80 | ((c >> 12) & 0x3F));
            out += (char)(0x80 | ((c >> 6) & 0x3F));
            out += (char)(0x80 | (c & 0x3F));
        }
    }
    return out;
}

ByteArray *NewBytes(const void *data, size_t size) {
    Entered inside;
    auto *array = At<ByteArray *(*)(ClassInfo *, intptr_t)>(Helper("RhpNewArray"))(
        At<ClassInfo *>(Helper("ByteArrayType")), (intptr_t)size);
    if (!array) throw LayerError("could not make a byte array");
    if (size) std::memcpy(array->m_Items, data, size);
    return array;
}

std::vector<uint8_t> Bytes(ByteArray *array) {
    if (!array) return {};
    return {array->m_Items, array->m_Items + array->capacity};
}

std::string ClassOf(Object *object) {
    if (!object) return "null";
    std::string name = TypeName(object->klass);
    if (!name.empty()) return name;
    char text[48];
    std::snprintf(text, sizeof text, "(type at %#lx)", (unsigned long)((uintptr_t)object->klass - Base()));
    return text;
}

std::string ShortClassOf(Object *object) {
    std::string name = ClassOf(object);
    size_t cut = name.find_last_of(".+");
    return cut == std::string::npos ? name : name.substr(cut + 1);
}

std::optional<int> IntFieldOf(Object *object, std::string_view name) {
    if (!object) return std::nullopt;
    for (const ClassInfo *info = object->klass; info; info = Parent(info)) {
        auto found = index.fields.find({TypeName(info), std::string(name)});
        if (found == index.fields.end()) continue;
        if (found->second.kind != "instance" || found->second.type != "System.Int32") return std::nullopt;
        int value;
        std::memcpy(&value, (char *)object + found->second.where, sizeof value);
        return value;
    }
    return std::nullopt;
}

bool IsA(Object *object, const ClassName &type) {
    if (!object) return false;
    const ClassInfo *wanted = type.Info();
    for (const ClassInfo *info = object->klass; info; info = Parent(info)) {
        if (info == wanted) return true;
        const MethodTableView *mt = View(info);
        auto *interfaces = (const ClassInfo *const *)&mt->vtable[mt->vtableSlots];
        for (int i = 0; i < mt->interfaces; i++) {
            if (interfaces[i] == wanted) return true;
        }
    }
    return false;
}

std::string EnumName(const ClassName &type, int value) {
    auto found = index.enumNames.find({type.FullName(), value});
    return found == index.enumNames.end() ? std::to_string(value) : found->second;
}

void SetElement(Array<Object *> *array, size_t index, Object *value) {
    if (!array || index >= array->capacity) throw LayerError("array index out of range");
    Entered inside;
    FieldName::AssignReference(&array->m_Items[index], value);
}

// A base size counts the header word before the object (its sync block) and the MethodTable pointer.
int32_t ValueSize(const ClassName &type) { return (int32_t)View(type.Info())->baseSize - 16; }

// The offsets are the index's (index.py), read off the collections' own code.
Refs SortedListValues(Object *sorted) {
    if (!sorted) throw LayerError("a sorted list is null");
    Entered inside;
    int size = *reinterpret_cast<int32_t *>((char *)sorted + Helper("SortedListSizeField"));
    Refs items;
    items.reserve(size > 0 ? size : 0);
    // Read again for each: making a reference may collect, which moves the array.
    for (int i = 0; i < size; i++) {
        auto *values = *reinterpret_cast<Array<Object *> **>((char *)sorted + Helper("SortedListValuesField"));
        if (!values || i >= (int)values->capacity) break;
        items.emplace_back(values->m_Items[i]);
    }
    return items;
}

std::vector<int> IntHashSetValues(Object *set) {
    if (!set) throw LayerError("a set is null");
    struct Entry {
        int32_t hashCode, next, value;
    };
    Entered inside;
    auto *entries = *reinterpret_cast<Array<Entry> **>((char *)set + Helper("IntHashSetEntriesField"));
    int count = *reinterpret_cast<int32_t *>((char *)set + Helper("IntHashSetCountField"));
    std::vector<int> values;
    for (int i = 0; entries && i < count && i < (int)entries->capacity; i++) {
        if (entries->m_Items[i].next >= -1) values.push_back(entries->m_Items[i].value);
    }
    return values;
}

namespace {
const ClassName MemoryStream{"mscorlib", "System.IO", "MemoryStream"};
// The trimmer kept only the constructors the game calls itself: (buffer, index, count, writable, publiclyVisible),
// (stream, encoding, leaveOpen).
const MethodName StreamOverBytes{
    MemoryStream, ".ctor", {"System.Byte[]", "System.Int32", "System.Int32", "System.Boolean", "System.Boolean"}};
const ClassName BinaryReader{"mscorlib", "System.IO", "BinaryReader"};
const MethodName ReaderOverStream{
    BinaryReader, ".ctor", {"System.IO.Stream", "System.Text.Encoding", "System.Boolean"}};

// The encoding the game's own readers get (LogicCarrierAIHandler.LoadFromFB's): a static, after its class's static
// constructor has run.
Object *ReaderEncoding() {
    Entered inside;
    uintptr_t nonGc = Helper("EncodingNonGcBase");
    At<void (*)(void *, void *)>(Helper("EnsureClassConstructor"))(At<char *>(nonGc) - 8, At<void *>(nonGc));
    char *statics = *At<char **>(Helper("EncodingGcCell"));
    return *reinterpret_cast<Object **>(statics + Helper("EncodingOffset"));
}
}  // namespace

void Names::StreamOverAllBytes(Object *stream, ByteArray *bytes, const MethodInfo *) {
    StreamOverBytes.As<void>()[stream](bytes, 0, bytes ? (int)bytes->capacity : 0, true, false);
}
void Names::ReaderOverUtf8(Object *reader, Object *stream, const MethodInfo *) {
    ReaderOverStream.As<void>()[reader](stream, ReaderEncoding(), false);
}

Object *NewBinaryReader(const std::vector<uint8_t> &bytes) {
    Object *stream = nullptr;
    return NewBinaryReader(bytes, &stream);
}

Object *NewBinaryReader(const std::vector<uint8_t> &bytes, Object **stream) {
    Entered inside;
    Object *array = NewBytes(bytes);
    *stream = MemoryStream.Get().CreateNewInstance();
    StreamOverBytes.As<void>()[*stream](array, 0, (int)bytes.size(), false, true);
    Object *reader = BinaryReader.Get().CreateNewInstance();
    ReaderOverStream.As<void>()[reader](*stream, ReaderEncoding(), false);
    return reader;
}

int64_t StreamPosition(Object *memoryStream) {
    static const MethodName GetPosition{MemoryStream, "get_Position", 0};
    return Run<int64_t>(GetPosition, memoryStream);
}

namespace {
const MethodName NewMemoryStream{MemoryStream, ".ctor", {"System.Int32"}};
const MethodName StreamToArray{MemoryStream, "ToArray", 0};
const ClassName BinaryWriter{"mscorlib", "System.IO", "BinaryWriter"};
const MethodName WriteUInt16{BinaryWriter, "Write", {"System.UInt16"}};
}  // namespace

// As TcpConnection.GetSendStream packs a message: a MemoryStream, a BinaryWriter over it made as the game's code makes
// one (the build has no constructor of its own: the index's field offsets), the type, the package. BinaryWriter
// buffers nothing a MemoryStream needs flushing for.
std::vector<uint8_t> PackWith(uint16_t type, const std::function<void(Object *)> &package) {
    Entered inside;
    Object *stream = MemoryStream.Get().CreateNewInstance();
    NewMemoryStream.As<void>()[stream](0);
    Object *writer = BinaryWriter.Get().CreateNewInstance();
    FieldName::AssignReference(reinterpret_cast<Object **>((char *)writer + Helper("BinaryWriterStreamField")), stream);
    FieldName::AssignReference(reinterpret_cast<Object **>((char *)writer + Helper("BinaryWriterEncodingField")),
                               ReaderEncoding());
    *reinterpret_cast<uint8_t *>((char *)writer + Helper("BinaryWriterFastUtf8Field")) = 1;
    WriteUInt16.As<void>()[writer](type);
    package(writer);
    return Bytes(StreamToArray.As<ByteArray *>()[stream]());
}

// As List<int>'s constructor and Add would make it: its own MethodTable, _items a new int[] holding the values, _size
// their count (both the index's: List`1<System.Int32>, found where the game passes a new one, and System.Int32[]).
Object *NewIntList(const std::vector<int> &values) {
    auto list = index.generics.find("System.Collections.Generic.List`1<System.Int32>");
    auto array = index.generics.find("System.Int32[]");
    if (list == index.generics.end() || array == index.generics.end()) {
        throw LayerError("the index has no List`1<System.Int32> or System.Int32[] (index.py finds them)");
    }
    Entered inside;
    auto *made = At<List<Object *> *(*)(ClassInfo *)>(Helper("RhpNewFast"))(At<ClassInfo *>(list->second.first));
    auto *items = At<Array<int32_t> *(*)(ClassInfo *, intptr_t)>(Helper("RhpNewArray"))(
        At<ClassInfo *>(array->second.first), (intptr_t)values.size());
    if (!made || !items) throw LayerError("could not make a list of ints");
    if (!values.empty()) std::memcpy(items->m_Items, values.data(), values.size() * sizeof(int32_t));
    FieldName::AssignReference((Object **)&made->items, (Object *)items);
    made->size = (int32_t)values.size();
    return made;
}
// As the game's code makes one (List<T>'s constructor inlined): its own MethodTable, _items the shared empty array.
List<Object *> *NewList(const ClassName &element) {
    std::string type = "System.Collections.Generic.List`1<" + element.FullName() + ">";
    auto found = index.generics.find(type);
    if (found == index.generics.end() || !found->second.second) {
        throw LayerError("the index has no " + type + " (index.py finds those the game's constructors make)");
    }
    Entered inside;
    auto *list = At<List<Object *> *(*)(ClassInfo *)>(Helper("RhpNewFast"))(At<ClassInfo *>(found->second.first));
    FieldName::AssignReference((Object **)&list->items, At<Object *>(found->second.second));
    return list;
}

}  // namespace hades::game
