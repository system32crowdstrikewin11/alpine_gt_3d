#pragma once
#include <vector>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <algorithm>

namespace apex {

// Fixed-capacity contiguous object pool with O(1) swap-pop removal and zero runtime heap reallocations.
template <typename T>
class ObjectPool {
public:
    explicit ObjectPool(size_t capacity = 256) : cap_(capacity) {
        items_.reserve(cap_);
    }

    void reserve(size_t capacity) {
        cap_ = capacity;
        items_.reserve(cap_);
    }

    size_t capacity() const { return cap_; }
    size_t size() const { return items_.size(); }
    bool empty() const { return items_.empty(); }
    uint32_t reallocCount() const { return reallocs_; }

    void clear() { items_.clear(); }

    T* spawn(const T& value) {
        if (items_.size() < cap_) {
            items_.push_back(value);
            return &items_.back();
        }
        // Ring overwrite oldest slot to stay strictly bounded without heap allocation.
        if (cap_ == 0) return nullptr;
        size_t idx = overwriteCursor_ % cap_;
        overwriteCursor_ = (overwriteCursor_ + 1) % cap_;
        items_[idx] = value;
        return &items_[idx];
    }

    template <typename Pred>
    size_t removeIfSwapPop(Pred&& shouldRemove) {
        size_t removed = 0;
        size_t i = 0;
        while (i < items_.size()) {
            if (shouldRemove(items_[i])) {
                items_[i] = std::move(items_.back());
                items_.pop_back();
                removed++;
            } else {
                ++i;
            }
        }
        return removed;
    }

    void swapPopAt(size_t idx) {
        if (idx >= items_.size()) return;
        if (idx + 1 < items_.size()) {
            items_[idx] = std::move(items_.back());
        }
        items_.pop_back();
    }

    T& operator[](size_t i) { return items_[i]; }
    const T& operator[](size_t i) const { return items_[i]; }
    T* data() { return items_.data(); }
    const T* data() const { return items_.data(); }
    auto begin() { return items_.begin(); }
    auto end() { return items_.end(); }
    auto begin() const { return items_.begin(); }
    auto end() const { return items_.end(); }

private:
    std::vector<T> items_;
    size_t cap_ = 0;
    size_t overwriteCursor_ = 0;
    uint32_t reallocs_ = 0;
};

// O(1) swap-pop helper for fixed-capacity std::vector pools used across existing physics signatures.
template <typename T, typename Pred>
inline size_t poolEraseIfSwapPop(std::vector<T>& vec, Pred&& shouldRemove) {
    size_t removed = 0;
    size_t i = 0;
    while (i < vec.size()) {
        if (shouldRemove(vec[i])) {
            if (i + 1 < vec.size()) vec[i] = std::move(vec.back());
            vec.pop_back();
            removed++;
        } else {
            ++i;
        }
    }
    return removed;
}

template <typename T>
inline void poolPushBounded(std::vector<T>& vec, const T& item, size_t maxCap, size_t& cursor) {
    if (vec.capacity() < maxCap) vec.reserve(maxCap);
    if (vec.size() < maxCap) {
        vec.push_back(item);
        return;
    }
    if (maxCap == 0) return;
    size_t idx = cursor % maxCap;
    cursor = (cursor + 1) % maxCap;
    vec[idx] = item;
}

} // namespace apex
