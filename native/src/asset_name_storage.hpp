#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace asset_name_storage {
// Database fallback names are text pointers, not script IDs. Keep their
// lifetime tied to the same complete database sweep as native SL user 4/8,
// without consuming the VM's finite 16-bit intern table.
class Store {
    struct Record { bool marked{}; };
    std::unordered_map<std::string, Record> names_;
    std::unordered_map<const char*, Record*> pointers_;
    std::mutex mutex_;
    size_t bytes_{};
    size_t max_names_, max_bytes_;
public:
    explicit Store(size_t names = 1u << 20, size_t bytes = 256u << 20)
        : max_names_(names), max_bytes_(bytes) {}

    const char* intern(std::string_view text) noexcept {
        try {
            std::lock_guard lock(mutex_);
            const std::string key(text);
            if (const auto found = names_.find(key); found != names_.end())
                return found->first.c_str();
            if (names_.size() >= max_names_ || text.size() >= max_bytes_ - bytes_) return nullptr;
            const auto [it, inserted] = names_.try_emplace(key);
            if (!inserted) return it->first.c_str();
            try {
                pointers_.emplace(it->first.c_str(), &it->second);
            } catch (...) {
                names_.erase(it);
                return nullptr;
            }
            bytes_ += text.size() + 1;
            return it->first.c_str();
        } catch (...) {
            return nullptr;
        }
    }

    // enumerate must visit every active AND stashed name while the engine
    // holds its database lock. A failed/partial walk retains everything.
    // Never hold this mutex across native calls: engine errors can longjmp.
    template<class Enumerate>
    bool collect(Enumerate enumerate, size_t& released, size_t& remaining) noexcept {
        released = 0;
        try {
            std::lock_guard lock(mutex_);
            remaining = names_.size();
            if (names_.empty()) return true;
            for (auto& [name, record] : names_) record.marked = false;
            const auto mark = [&](const char* pointer) {
                if (const auto it = pointers_.find(pointer); it != pointers_.end()) it->second->marked = true;
            };
            if (!enumerate(mark)) return false;
            for (auto it = names_.begin(); it != names_.end();) {
                if (it->second.marked) { ++it; continue; }
                pointers_.erase(it->first.c_str());
                bytes_ -= it->first.size() + 1;
                it = names_.erase(it);
                ++released;
            }
            remaining = names_.size();
            return true;
        } catch (...) {
            return false;
        }
    }
};
}
