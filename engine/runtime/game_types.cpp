// The runtime layer's generic instantiations, methods and fields (game.hpp's Class, MethodName and FieldName).
#include "game_internal.hpp"

namespace hades::game {

// ---- Generic instantiations and a type's own code (Class's calls)
// -----------------------------------------------------

namespace {

// The library's loaded segment holding an address: MethodTables are read only within the one they are in.
struct Segment {
    uintptr_t start = 0, end = 0;
};

Segment SegmentOf(uintptr_t address) {
    struct Search {
        uintptr_t address, base;
        Segment found;
    } search{address, reinterpret_cast<uintptr_t>(base), {}};
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data) {
            auto *s = static_cast<Search *>(data);
            if (info->dlpi_addr != s->base) return 0;
            for (int i = 0; i < info->dlpi_phnum; i++) {
                const ElfW(Phdr) &h = info->dlpi_phdr[i];
                if (h.p_type != PT_LOAD) continue;
                uintptr_t start = info->dlpi_addr + h.p_vaddr, end = start + h.p_memsz;
                if (s->address >= start && s->address < end) s->found = {start, end};
            }
            return 1;
        },
        &search);
    return search.found;
}

// A 32-bit relative pointer (the MethodTable's optional fields here), resolved.
uintptr_t Relative(uintptr_t at) { return at + *reinterpret_cast<const int32_t *>(at); }

// Where a MethodTable's optional fields start: after its vtable and its interface map.
uintptr_t OptionalFields(const ClassInfo *info) {
    const MethodTableView *mt = View(info);
    return reinterpret_cast<uintptr_t>(info) + 0x18 + 8 * (uintptr_t)mt->vtableSlots + 8 * (uintptr_t)mt->interfaces;
}

// The type arguments in a generic instantiation's name, split at its top level.
std::vector<std::string> TypeArguments(const std::string &name) {
    std::vector<std::string> arguments;
    size_t open = name.find('<');
    if (open == std::string::npos || name.back() != '>') return arguments;
    int nesting = 0;
    std::string current;
    for (size_t i = open + 1; i + 1 < name.size(); i++) {
        char c = name[i];
        if (c == '<') nesting++;
        if (c == '>') nesting--;
        if (c == ',' && nesting == 0) {
            arguments.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    arguments.push_back(current);
    return arguments;
}

std::mutex foundLock;

}  // namespace

Class::Class(Object *object) : info_(object ? *reinterpret_cast<ClassInfo **>(object) : nullptr) {}

// An instantiation the index names is taken as it is. Otherwise one it names of the same definition is the template:
// the optional field holding its type argument (a relative pointer to the argument's MethodTable, the definition's in
// the field before it, as the build lays out a one-argument instantiation) is found, and the template's segment is
// searched for the MethodTable alike in its first word, parent, vtable and interface counts and definition, whose
// field holds the wanted argument.
Class Class::GetGeneric(const std::vector<Class> &arguments) const {
    // The definition by its name: the Class ClassName gives for it (the index names some definitions' MethodTables).
    std::string definition = definition_.empty() ? TypeName(info_) : definition_;
    if (definition.find('`') == std::string::npos || definition.find('<') != std::string::npos) {
        throw LayerError("GetGeneric of " + str() + ", which is no generic definition");
    }
    return Definition(definition).Instantiate(arguments);
}

Class Class::Instantiate(const std::vector<Class> &arguments) const {
    std::string name = definition_ + "<";
    for (size_t i = 0; i < arguments.size(); i++) {
        if (!arguments[i].info_) throw LayerError("GetGeneric of " + definition_ + " with a missing type argument");
        name += (i ? "," : "") + TypeName(arguments[i].info_);
    }
    name += ">";
    LockGuard guard(foundLock);
    auto known = index.generics.find(name);
    if (known != index.generics.end()) return Class(At<ClassInfo *>(known->second.first));
    if (arguments.size() != 1)
        throw LayerError("the index has no " + name + " (only one-argument ones are searched for)");
    uintptr_t wanted = reinterpret_cast<uintptr_t>(arguments[0].info_);
    for (const auto &[templateName, entry] : index.generics) {
        if (templateName.compare(0, definition_.size() + 1, definition_ + "<") != 0) continue;
        std::vector<std::string> templateArguments = TypeArguments(templateName);
        if (templateArguments.size() != 1) continue;
        ClassInfo *argument = TypeInfo(templateArguments[0]);
        if (!argument) continue;
        auto *pattern = At<ClassInfo *>(entry.first);
        uintptr_t fields = OptionalFields(pattern), at = 0;
        for (uintptr_t k = 4; k < 64 && !at; k += 4) {
            if (Relative(fields + k) == reinterpret_cast<uintptr_t>(argument)) at = k;
        }
        if (!at) continue;
        uintptr_t definition = Relative(fields + at - 4);
        const MethodTableView *p = View(pattern);
        Segment segment = SegmentOf(entry.first + reinterpret_cast<uintptr_t>(base));
        for (uintptr_t c = segment.start; c + 0x200 < segment.end; c += 8) {
            auto *candidate = reinterpret_cast<const MethodTableView *>(c);
            if (candidate->flags != p->flags || candidate->baseSize != p->baseSize ||
                candidate->related != p->related || candidate->vtableSlots != p->vtableSlots ||
                candidate->interfaces != p->interfaces) {
                continue;
            }
            uintptr_t optional = OptionalFields(reinterpret_cast<const ClassInfo *>(c));
            if (optional + at + 4 > segment.end) continue;
            if (Relative(optional + at) != wanted || Relative(optional + at - 4) != definition) continue;
            index.generics.emplace(name, std::make_pair(c - reinterpret_cast<uintptr_t>(base), 0ull));
            index.typeNames.emplace(c - reinterpret_cast<uintptr_t>(base), name);
            return Class(reinterpret_cast<ClassInfo *>(c));
        }
    }
    throw LayerError("the build has no " + name + " (no code of the game's makes one)");
}

// An array type's MethodTable: the index's, else one alike in kind and vtable to a known array's, of this element
// (an array's RelatedType). The known arrays: those the index names, and the empty arrays it lists for List`1s.
Object *Class::NewArrayOf(size_t length) const {
    if (!info_) throw LayerError("NewArray of a missing class");
    std::string name = TypeName(info_) + "[]";
    ClassInfo *arrayType = nullptr;
    {
        LockGuard guard(foundLock);
        auto known = index.generics.find(name);
        if (known != index.generics.end()) arrayType = At<ClassInfo *>(known->second.first);
        std::vector<const ClassInfo *> patterns;
        for (const auto &[generic, entry] : index.generics) {
            if (!arrayType && generic.size() > 2 && generic.compare(generic.size() - 2, 2, "[]") == 0) {
                patterns.push_back(At<ClassInfo *>(entry.first));
            }
            if (!arrayType && entry.second) patterns.push_back(*At<ClassInfo **>(entry.second));
        }
        for (const ClassInfo *pattern : patterns) {
            if (arrayType) break;
            const MethodTableView *p = View(pattern);
            Segment segment = SegmentOf(reinterpret_cast<uintptr_t>(pattern));
            for (uintptr_t c = segment.start; c + 0x40 < segment.end; c += 8) {
                auto *candidate = reinterpret_cast<const MethodTableView *>(c);
                if (reinterpret_cast<uintptr_t>(candidate->related) != reinterpret_cast<uintptr_t>(info_) ||
                    (candidate->flags & 0x30000) != (p->flags & 0x30000) || candidate->vtableSlots != p->vtableSlots ||
                    candidate->baseSize != p->baseSize) {
                    continue;
                }
                arrayType = reinterpret_cast<ClassInfo *>(c);
                index.generics.emplace(name, std::make_pair(c - reinterpret_cast<uintptr_t>(base), 0ull));
                index.typeNames.emplace(c - reinterpret_cast<uintptr_t>(base), name);
                break;
            }
        }
    }
    if (!arrayType) throw LayerError("the build has no " + name);
    // RhpNewArray sizes every object as 24 bytes and its elements (index.py, RhNewString): right for an array of one
    // dimension, and for nothing else.
    if (View(arrayType)->baseSize != 24) throw LayerError(name + " is not an array RhpNewArray can make");
    Entered inside;
    return At<Object *(*)(ClassInfo *, intptr_t)>(Helper("RhpNewArray"))(arrayType, (intptr_t)length);
}

namespace {

// Each method of the index's whose code a MethodTable reaches: its vtable's slots, and the tables its optional
// fields point to (the sealed vtable among them, where the methods implementing interfaces are), read as relative
// pointers while they land on code the index names.
std::vector<const MethodEntry *> ReachedMethods(const ClassInfo *info) {
    static std::map<uintptr_t, const MethodEntry *> byAddress = [] {
        std::map<uintptr_t, const MethodEntry *> made;
        for (const auto &[owner, entries] : index.methods) {
            for (const MethodEntry &entry : entries) made.emplace(entry.address, &entry);
        }
        return made;
    }();
    std::vector<const MethodEntry *> reached;
    auto add = [&](uintptr_t code) {
        if (code < reinterpret_cast<uintptr_t>(base)) return false;
        auto found = byAddress.find(code - reinterpret_cast<uintptr_t>(base));
        if (found == byAddress.end()) return false;
        reached.push_back(found->second);
        return true;
    };
    const MethodTableView *mt = View(info);
    for (int i = 0; i < mt->vtableSlots; i++) add(reinterpret_cast<uintptr_t>(mt->vtable[i]));
    Segment own = SegmentOf(reinterpret_cast<uintptr_t>(info));
    uintptr_t fields = OptionalFields(info);
    for (uintptr_t k = 0; k < 32 && fields + k + 4 <= own.end; k += 4) {
        uintptr_t table = Relative(fields + k);
        Segment segment = SegmentOf(table);
        if (!segment.start) continue;
        for (int i = 0, misses = 0; i < 512 && misses < 2 && table + 4 * i + 4 <= segment.end; i++) {
            misses = add(Relative(table + 4 * i)) ? 0 : misses + 1;
        }
    }
    return reached;
}

}  // namespace

MethodBase Class::GetMethod(const std::string &name, int parameters) const {
    std::string describe = str() + ": " + name + "(" + std::to_string(parameters) + " parameters)";
    if (!info_) throw LayerError("GetMethod " + describe + " on a missing class");
    auto fits = [&](const MethodEntry *entry, bool explicitly) {
        if ((int)entry->parameters.size() != parameters) return false;
        if (entry->name == name) return true;
        return explicitly && entry->name.size() > name.size() + 1 &&
               entry->name.compare(entry->name.size() - name.size() - 1, name.size() + 1, "." + name) == 0;
    };
    for (bool explicitly : {false, true}) {
        for (const ClassInfo *c = info_; c; c = Parent(c)) {
            for (const MethodEntry *entry : ReachedMethods(c)) {
                if (fits(entry, explicitly)) return MethodBase(At<void *>(entry->address), describe);
            }
        }
    }
    // Not reached through the MethodTable: by name, where the build has a single method so named.
    for (const ClassInfo *c = info_; c; c = Parent(c)) {
        std::string type = TypeName(c);
        if (type.find('<') != std::string::npos) type = type.substr(0, type.find('<'));
        auto found = index.methods.find(type);
        if (found == index.methods.end()) continue;
        std::vector<const MethodEntry *> matches;
        for (const MethodEntry &entry : found->second) {
            if (fits(&entry, false)) matches.push_back(&entry);
        }
        if (matches.size() == 1) return MethodBase(At<void *>(matches[0]->address), describe);
        if (matches.size() > 1) {
            std::string reachedNames;
            if (std::getenv("HADES_AOT_REACH")) {
                for (const MethodEntry *r : ReachedMethods(info_)) reachedNames += " " + r->name;
            }
            throw LayerError("method " + describe + ": " + std::to_string(matches.size()) +
                             " instantiations' code so named, none reached from its MethodTable" + reachedNames);
        }
    }
    throw LayerError("method " + describe + ": not found");
}

MethodBase MethodBase::GetGeneric(const std::vector<Class> &) const {
    throw LayerError("generic method " + describe_ +
                     ": NativeAOT compiled generic methods ahead of time only; none is instantiated at run time");
}

MethodName::MethodName(const ClassName &owner, const char *name, int parameters)
    : owner_(owner), name_(name), parameters_(parameters) {
    LockGuard guard(Names::Lock());
    Names::Methods().push_back(this);
}
MethodName::MethodName(const ClassName &owner, const char *name, std::vector<const char *> parameterTypes)
    : owner_(owner), name_(name), parameters_((int)parameterTypes.size()), parameterTypes_(std::move(parameterTypes)) {
    LockGuard guard(Names::Lock());
    Names::Methods().push_back(this);
}
std::string MethodName::Describe() const {
    std::string parameters;
    if (parameterTypes_.empty() && parameters_ >= 0) {
        parameters = std::to_string(parameters_) + " parameter" + (parameters_ == 1 ? "" : "s");
    } else {
        for (const char *type : parameterTypes_) parameters += (parameters.empty() ? "" : ", ") + std::string(type);
    }
    return owner_.Describe() + ": " + name_ + "(" + parameters + ")";
}
void *MethodName::Code() const {
    std::string why = Names::Resolve(*this);
    if (!why.empty()) throw LayerError("method " + Describe() + ": " + why);
    return code_;
}

FieldName::FieldName(const ClassName &owner, const char *name) : owner_(owner), name_(name) {
    LockGuard guard(Names::Lock());
    Names::Fields().push_back(this);
}
std::string FieldName::Describe() const { return owner_.Describe() + ": " + name_; }
bool FieldName::IsStatic() const {
    std::string why = Names::Resolve(*this);
    if (!why.empty()) throw LayerError("field " + Describe() + ": " + why);
    return kind_ != 0;
}
void *FieldName::Address(Object *instance) const {
    std::string why = Names::Resolve(*this);
    if (!why.empty()) throw LayerError("field " + Describe() + ": " + why);
    switch (kind_) {
        case 0:
            if (!instance) throw LayerError("field " + Describe() + " read on a null object");
            return (char *)instance + where_;
        case 1: {
            char *statics = *At<char **>(where_);
            if (!statics) throw LayerError("field " + Describe() + ": its class's statics are not made yet");
            return statics + value_;
        }
        case 2:
            return At<void *>(where_);
        default:
            throw LayerError("field " + Describe() + " is a constant: use Constant");
    }
}
void FieldName::CheckWidth(size_t size, bool pointer) const {
    static const bool auditing = getenv("HADES_AOT_WIDTHS") != nullptr;
    if (!auditing || type_.empty()) return;
    static const std::map<std::string, size_t> primitives{
        {"System.Boolean", 1}, {"System.Byte", 1},   {"System.SByte", 1},  {"System.Int16", 2},  {"System.UInt16", 2},
        {"System.Char", 2},    {"System.Int32", 4},  {"System.UInt32", 4}, {"System.Single", 4}, {"System.Int64", 8},
        {"System.UInt64", 8},  {"System.Double", 8}, {"System.IntPtr", 8}, {"System.UIntPtr", 8}};
    size_t expected = 0;
    bool reference = false;
    auto primitive = primitives.find(type_);
    if (primitive != primitives.end()) {
        expected = primitive->second;
    } else if (type_ == "System.String" || type_ == "System.Object" || type_.back() == ']' || [&] {
                   for (const char *collection :
                        {"List`1<", "Dictionary`2<", "HashSet`1<", "SortedList`2<", "Queue`1<", "Stack`1<"}) {
                       if (type_.rfind(std::string("System.Collections.Generic.") + collection, 0) == 0) return true;
                   }
                   return false;
               }()) {
        expected = 8;
        reference = true;
    } else {
        return;  // an enum, a struct or a class: not told apart by name here
    }
    if (size == expected && (!pointer || reference || type_ == "System.IntPtr" || type_ == "System.UIntPtr")) return;
    static std::mutex lock;
    static std::set<std::string> told;
    std::string line = "width: " + Describe() + " is " + type_ + " (" + std::to_string(expected) + " bytes), used as " +
                       std::to_string(size) + (pointer ? " (a pointer)" : "") + "\n";
    LockGuard guard(lock);
    if (told.insert(line).second) (void)!write(2, line.data(), line.size());
}

int64_t FieldName::ConstantValue() const {
    std::string why = Names::Resolve(*this);
    if (!why.empty() || kind_ != 3) throw LayerError("field " + Describe() + " is no constant the index knows");
    return value_;
}
void FieldName::AssignReference(Object **slot, Object *value) {
    void *helper = At<void *>(Helper("RhpAssignRef"));
    register Object **x14 asm("x14") = slot;
    register Object *x15 asm("x15") = value;
    asm volatile("blr %2" : "+r"(x14), "+r"(x15) : "r"(helper) : "x12", "x16", "x17", "x30", "memory");
}

}  // namespace hades::game
