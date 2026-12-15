// .NET's HashSet<int> iteration order, where the watcher's output follows it: entries in the order their slots were
// taken, a removed entry's slot going to the next value added (the most recently freed first), as
// System.Collections.Generic.HashSet<T> does.
#pragma once

#include <unordered_map>
#include <vector>

namespace hades::watcher::dotnet {

class IntSet {
public:
    bool Contains(int value) const { return index_.count(value) > 0; }
    int Count() const { return (int)index_.size(); }

    bool Add(int value) {
        if (Contains(value)) return false;
        int slot;
        if (!free_.empty()) {
            slot = free_.back();
            free_.pop_back();
            slots_[slot] = {value, true};
        } else {
            slot = (int)slots_.size();
            slots_.push_back({value, true});
        }
        index_[value] = slot;
        return true;
    }

    bool Remove(int value) {
        auto found = index_.find(value);
        if (found == index_.end()) return false;
        slots_[found->second].used = false;
        free_.push_back(found->second);
        index_.erase(found);
        return true;
    }

    // As HashSet.RemoveWhere: the matches removed in slot order.
    template <typename F> int RemoveWhere(F match) {
        int removed = 0;
        for (size_t slot = 0; slot < slots_.size(); slot++) {
            if (slots_[slot].used && match(slots_[slot].value)) {
                Remove(slots_[slot].value);
                removed++;
            }
        }
        return removed;
    }

    // The values in iteration order.
    std::vector<int> Values() const {
        std::vector<int> values;
        for (const Slot &slot : slots_) {
            if (slot.used) values.push_back(slot.value);
        }
        return values;
    }

private:
    struct Slot {
        int value;
        bool used;
    };
    std::vector<Slot> slots_;
    std::vector<int> free_;
    std::unordered_map<int, int> index_;
};

}  // namespace hades::watcher::dotnet
