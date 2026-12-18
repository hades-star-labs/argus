// The runtime layer's hooks and virtual calls (game.hpp).
#include "game_internal.hpp"

namespace hades::game {

// ---- Hooks and virtual calls ----------------------------------------------------------------------------------------

// A method hooked again gets the new hook in front: its `original` is the earlier hook, and the jump And64InlineHook
// wrote at the method's start (ldr x17, #8; br x17; its target, after a nop when that aligns it) is pointed at the new
// one, its target swapped in one aligned store. The NativeAOT build needs that where two parts of the pilot want one
// method (tap's recording and crypto.cpp's Decrypt; tap's reconnect and callbacks_aot.cpp's).
void HookAddress(const MethodName &method, void *replacement, void **original) {
    static std::mutex lock;
    static std::map<void *, void *> hooked;  // the method's code -> its front hook
    LockGuard guard(lock);
    void *code = method.Code();
    auto found = hooked.find(code);
    if (found != hooked.end()) {
        auto *words = static_cast<uint32_t *>(code);
        if (words[0] == 0xD503201F) words++;  // nop
        if (words[0] != 0x58000051 || words[1] != 0xD61F0220 || reinterpret_cast<uintptr_t>(words + 2) % 8 ||
            *reinterpret_cast<void **>(words + 2) != found->second) {
            throw LayerError("method " + method.Describe() + " is hooked already, in a way this layer cannot chain");
        }
        *original = found->second;
        __atomic_store_n(reinterpret_cast<void **>(words + 2), replacement, __ATOMIC_SEQ_CST);
        found->second = replacement;
        return;
    }
    *original = nullptr;
    A64HookFunction(code, replacement, original);
    if (!*original) throw LayerError("could not hook method " + method.Describe());
    hooked[code] = replacement;
}

void *ValueMethodCode(const MethodName &method) {
    auto *code = static_cast<const uint32_t *>(method.Code());
    if (code[0] != 0x91002000 || (code[1] & 0xFC000000) != 0x14000000) return method.Code();  // add x0, x0, #8; b
    int32_t offset = (int32_t)(code[1] << 6) >> 6;
    return (void *)(reinterpret_cast<uintptr_t>(&code[1]) + (intptr_t)offset * 4);
}

namespace {
const ClassName SystemObject{"mscorlib", "System", "Object"};
const ClassName SystemDelegate{"mscorlib", "System", "Delegate"};
// What the game's code calls after allocating a delegate (its delegate initialiser stubs, 66253 0xcbb978).
const MethodName InitializeClosedInstance{
    SystemDelegate, "InitializeClosedInstance", {"System.Object", "System.IntPtr"}};

ClassInfo *TypeOrInstantiation(const std::string &type) {
    if (ClassInfo *info = TypeInfo(type)) return info;
    auto found = index.generics.find(type);
    if (found == index.generics.end()) {
        throw LayerError("the index has no type " + type + " (index.py lists the instantiations the game makes)");
    }
    return At<ClassInfo *>(found->second.first);
}

// The vtable slot of one of base's methods, as described at NewDerived.
int SlotOf(const ClassName &base, const Override &method) {
    const MethodTableView *mt = View(base.Info());
    auto codesOf = [&](const std::string &type) {
        std::set<const void *> codes;
        auto found = index.methods.find(type);
        if (found == index.methods.end()) return codes;
        for (const MethodEntry &entry : found->second) {
            if (!entry.isStatic && entry.name == method.method && (int)entry.parameters.size() == method.parameters) {
                codes.insert(At<void *>(entry.address));
            }
        }
        return codes;
    };
    std::set<const void *> own = codesOf(base.FullName());
    // The game's classes derived from base directly, with their own code for the method.
    std::vector<std::pair<const MethodTableView *, std::set<const void *>>> derived;
    for (const auto &[name, address] : index.types) {
        const ClassInfo *info = At<const ClassInfo *>(address);
        if (Parent(info) != base.Info()) continue;
        std::set<const void *> codes = codesOf(name);
        if (!codes.empty()) derived.emplace_back(View(info), std::move(codes));
    }
    if (own.empty() && derived.empty()) {
        throw LayerError("neither " + base.FullName() + " nor a class of the game derived from it has code for " +
                         method.method);
    }
    std::vector<int> slots;
    for (int slot = 0; slot < mt->vtableSlots; slot++) {
        if (!own.empty() && !own.count(mt->vtable[slot])) continue;
        bool all = true;
        for (const auto &[other, codes] : derived)
            all = all && slot < other->vtableSlots && codes.count(other->vtable[slot]);
        if (all) slots.push_back(slot);
    }
    if (slots.size() != 1) {
        throw LayerError(std::to_string(slots.size()) + " vtable slots of " + base.FullName() + " could be " +
                         method.method);
    }
    return slots[0];
}
}  // namespace

Object *NewDelegate(const std::string &type, void *code, Object *target) {
    ClassInfo *info = TypeOrInstantiation(type);
    Entered inside;
    Object *made = At<Object *(*)(ClassInfo *)>(Helper("RhpNewFast"))(info);
    if (!target) target = SystemObject.Get().CreateNewInstance();
    InitializeClosedInstance.As<void>()[made](target, code);
    return made;
}

Object *NewDerived(const ClassName &base, const std::vector<Override> &overrides) {
    static std::mutex lock;
    static std::map<std::vector<std::pair<std::string, const void *>>, ClassInfo *> made;
    std::vector<std::pair<std::string, const void *>> key{{base.FullName(), nullptr}};
    for (const Override &o : overrides) key.emplace_back(o.method, o.code);
    ClassInfo *derived;
    {
        LockGuard guard(lock);
        auto found = made.find(key);
        if (found != made.end()) {
            derived = found->second;
        } else {
            const MethodTableView *mt = View(base.Info());
            std::vector<int> slots;
            for (const Override &o : overrides) slots.push_back(SlotOf(base, o));
            // The copy takes what lies before the MethodTable (the collector's GCDesc for a class with references) and
            // after its vtable and interface map (the optional fields the flags say it has), more than either needs.
            constexpr size_t before = 512, after = 256;
            size_t table = offsetof(MethodTableView, vtable) + sizeof(void *) * (mt->vtableSlots + mt->interfaces);
            auto *copy = static_cast<char *>(::operator new(before + table + after, std::align_val_t(16)));
            std::memcpy(copy, reinterpret_cast<const char *>(mt) - before, before + table + after);
            auto *view = reinterpret_cast<MethodTableView *>(copy + before);
            view->related = mt;
            view->hashCode ^= 0x5a5a5a5a;
            for (size_t i = 0; i < overrides.size(); i++) view->vtable[slots[i]] = overrides[i].code;
            derived = reinterpret_cast<ClassInfo *>(view);
            made.emplace(key, derived);
        }
    }
    Entered inside;
    return At<Object *(*)(ClassInfo *)>(Helper("RhpNewFast"))(derived);
}

VirtualMethod Virtual(Object *object, const MethodName &method) {
    if (!object) throw LayerError("virtual call of " + method.Describe() + " on a null object");
    // By name, on the object's class and up.
    for (const ClassInfo *info = object->klass; info; info = Parent(info)) {
        std::string type = TypeName(info);
        if (type.empty()) continue;
        if (const MethodEntry *entry = Names::Find(type, method, nullptr)) return {nullptr, At<void *>(entry->address)};
        if (info == method.Owner().Info()) break;
    }
    // Through the vtable slot the declared method's code has in its own class.
    void *declared = method.Code();
    const MethodTableView *owner = View(method.Owner().Info());
    for (int slot = 0; slot < owner->vtableSlots; slot++) {
        if (owner->vtable[slot] != declared) continue;
        const MethodTableView *mt = View(object->klass);
        if (slot < mt->vtableSlots) return {nullptr, mt->vtable[slot]};
    }
    throw LayerError("no implementation of " + method.Describe() + " found for " + ClassOf(object));
}

}  // namespace hades::game
