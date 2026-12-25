// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#pragma once

#include <cstddef>
#include <functional>
#include <list>
#include <unordered_map>
#include <utility>

namespace xc::util {

template <typename Key, typename Val, typename Hash = std::hash<Key>>
class LruCache {
public:
    explicit LruCache(size_t cap = 128) : capacity_(cap > 0 ? cap : 1) {}

    bool get(const Key& key, Val& out) {
        auto it = index_.find(key);
        if (it == index_.end()) return false;
        items_.splice(items_.begin(), items_, it->second);
        out = it->second->second;
        return true;
    }

    void put(Key key, Val val) {
        auto it = index_.find(key);
        if (it != index_.end()) {
            it->second->second = std::move(val);
            items_.splice(items_.begin(), items_, it->second);
            return;
        }
        items_.emplace_front(std::move(key), std::move(val));
        index_[items_.front().first] = items_.begin();
        while (items_.size() > capacity_) {
            index_.erase(items_.back().first);
            items_.pop_back();
        }
    }

    void clear() {
        index_.clear();
        items_.clear();
    }

    size_t size() const { return items_.size(); }
    void setCapacity(size_t cap) {
        capacity_ = cap > 0 ? cap : 1;
        while (items_.size() > capacity_) {
            index_.erase(items_.back().first);
            items_.pop_back();
        }
    }

private:
    size_t capacity_;
    std::list<std::pair<Key, Val>> items_;
    std::unordered_map<Key, typename std::list<std::pair<Key, Val>>::iterator, Hash> index_;
};

}  // namespace xc::util
