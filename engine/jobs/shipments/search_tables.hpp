#pragma once

// The planner's search (shipment_plan.cpp) keeps its queue and the states it has reached in these.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace hades::pilot::shipment_plan::search {

// A binary min-heap of 64-bit values, growing by half again when full.
class MinHeap {
public:
    int64_t Bytes() const { return (int64_t)items_.size() * 8; }

    void Push(uint64_t item) {
        if (count_ == items_.size()) items_.resize(items_.size() + items_.size() / 2);
        size_t i = count_++;
        while (i > 0) {
            size_t parent = (i - 1) >> 1;
            if (items_[parent] <= item) break;
            items_[i] = items_[parent];
            i = parent;
        }
        items_[i] = item;
    }

    bool TryPop(uint64_t &item) {
        if (count_ == 0) return false;
        item = items_[0];
        uint64_t last = items_[--count_];
        size_t i = 0;
        while (true) {
            size_t child = 2 * i + 1;
            if (child >= count_) break;
            if (child + 1 < count_ && items_[child + 1] < items_[child]) child++;
            if (items_[child] >= last) break;
            items_[i] = items_[child];
            i = child;
        }
        items_[i] = last;
        return true;
    }

private:
    std::vector<uint64_t> items_ = std::vector<uint64_t>(1024);
    size_t count_ = 0;
};

// Each state reached with its cost and the state it was reached from: open addressing over a power of two of slots,
// filled to three quarters.
class StateTable {
public:
    static constexpr uint64_t Empty = ~0ULL;
    static constexpr int SlotBytes = 24;

    struct Entry {
        int64_t Cost;
        uint64_t From;
    };

    explicit StateTable(size_t slots) { Resize(slots); }

    size_t Count() const { return count_; }
    size_t Capacity() const { return keys_.size() / 4 * 3; }
    size_t Slots() const { return keys_.size(); }
    int64_t Bytes() const { return (int64_t)keys_.size() * SlotBytes; }

    Entry *Find(uint64_t key) {
        size_t slot = Locate(key);
        return keys_[slot] == key ? &entries_[slot] : nullptr;
    }

    // The entry for key, added (with known false) when missing.
    Entry &GetOrAdd(uint64_t key, bool &known) {
        size_t slot = Locate(key);
        known = keys_[slot] == key;
        if (!known) {
            keys_[slot] = key;
            entries_[slot] = {0, 0};
            count_++;
        }
        return entries_[slot];
    }

    void Resize(size_t slots) {
        std::vector<uint64_t> keys(slots, Empty);
        std::vector<Entry> entries(slots);
        keys.swap(keys_);
        entries.swap(entries_);
        for (size_t i = 0; i < keys.size(); i++) {
            if (keys[i] == Empty) continue;
            size_t slot = Locate(keys[i]);
            keys_[slot] = keys[i];
            entries_[slot] = entries[i];
        }
    }

private:
    size_t Locate(uint64_t key) const {
        size_t mask = keys_.size() - 1;
        uint64_t hash = key * 0x9E3779B97F4A7C15ULL;
        size_t slot = (size_t)(hash >> 20) & mask;
        while (keys_[slot] != Empty && keys_[slot] != key) slot = (slot + 1) & mask;
        return slot;
    }

    std::vector<uint64_t> keys_;
    std::vector<Entry> entries_;
    size_t count_ = 0;
};

}  // namespace hades::pilot::shipment_plan::search
