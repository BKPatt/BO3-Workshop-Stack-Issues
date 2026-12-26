#pragma once

#include <algorithm>
#include <cstddef>
#include <memory>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace script_residency {

using Bytes = std::vector<unsigned char>;
using Buffer = std::shared_ptr<Bytes>;

// The engine writes resolved imports and string references into these buffers.
// Equal fresh bytecode does not make buffers interchangeable across VM loads.
// The caller supplies a fresh buffer per load and holds the owning VM/DB lock.
class Store {
public:
    void reserve(size_t count) { buffers_.reserve(count); }

    void retain(const Buffer& buffer) {
        if (!buffer || std::find(buffers_.begin(), buffers_.end(), buffer) != buffers_.end()) return;
        buffers_.push_back(buffer);
        bytes_ += buffer->size();
    }

    size_t size() const noexcept { return buffers_.size(); }
    size_t bytes() const noexcept { return bytes_; }
    auto begin() const noexcept { return buffers_.begin(); }
    auto end() const noexcept { return buffers_.end(); }

private:
    // Native DB stashes may still point to older loads. Reclamation requires
    // proving their retirement; a content hash cannot establish that lifetime.
    std::vector<Buffer> buffers_;
    size_t bytes_{};
};

// Preserve the immutable input to the general planners after an earlier
// verified adapter has replaced a script. Native linkage changes the output
// allocation; it must never change this checkpoint or make the next pass
// restart from the displaced provider bytes.
struct Basis {
    std::string name, provider, original_digest;
    const unsigned char* original{};
    Bytes bytes;
    bool protected_contract{};
};
using Checkpoint = std::shared_ptr<const Basis>;

class Lineage {
public:
    Checkpoint find(const unsigned char* buffer, std::string_view name,
                    std::string_view provider) const {
        const auto found = sources_.find(buffer);
        if (found == sources_.end() || found->second->name != name ||
            found->second->provider != provider) return {};
        return found->second;
    }

    // Prepare all map allocations before the caller publishes any DB header.
    // Output buffers must already be resident, even if preparation fails.
    void record(const std::vector<std::pair<Buffer, Checkpoint>>& outputs) {
        auto next = sources_;
        for (const auto& [buffer, basis] : outputs) {
            if (!buffer || buffer->empty() || !basis || basis->bytes.empty() || !basis->original || basis->original_digest.empty())
                throw std::runtime_error("Incomplete script transform lineage");
            const auto [found, inserted] = next.emplace(buffer->data(), basis);
            if (!inserted && found->second != basis)
                throw std::runtime_error("Resident script lineage changed ownership");
        }
        size_t bytes = 0;
        std::set<const Basis*> counted;
        for (const auto& [_, basis] : next) if (counted.insert(basis.get()).second) {
            constexpr size_t limit = 256 * 1024 * 1024;
            if (basis->bytes.size() > limit - bytes)
                throw std::runtime_error("Script transform checkpoint budget exhausted");
            bytes += basis->bytes.size();
        }
        sources_.swap(next);
        bytes_ = bytes;
    }

    void clear() noexcept { sources_.clear(); bytes_ = 0; }
    size_t size() const noexcept { return sources_.size(); }
    size_t bytes() const noexcept { return bytes_; }

private:
    std::map<const unsigned char*, Checkpoint> sources_;
    size_t bytes_{};
};

}
