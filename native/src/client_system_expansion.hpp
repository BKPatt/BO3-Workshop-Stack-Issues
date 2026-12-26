#pragma once
#include "client_systems.hpp"
#include "client_system_profile.hpp"
#include "native_bridge.hpp"
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"

namespace client_system_expansion {
struct State {
    native_bridge::Code code;
    client_systems::Runtime runtime;
    std::array<weapon_patch::Edit, 8> edits{};
    weapon_patch::Transaction transaction;
    std::array<native_compat::AddressRange, 4> ranges{};
    bool legacy{}, prepared{};
    uint32_t failed_rva{};

    bool prepare(uintptr_t image, bool old, const std::array<uintptr_t, 3>& callbacks) {
        if (prepared || !code.prepare(image)) return false;
        legacy = old;
        const auto shift = old ? 0x6c0u : 0u;
        runtime.server_get = reinterpret_cast<decltype(runtime.server_get)>(image + 0x21f4930 + shift);
        runtime.server_set = reinterpret_cast<decltype(runtime.server_set)>(image + 0x21f5870 + shift);
        runtime.client_get = reinterpret_cast<decltype(runtime.client_get)>(image + 0x1321130);
        runtime.add_int = reinterpret_cast<decltype(runtime.add_int)>(image + 0x12e9890);
        std::array<uintptr_t, 3> bridges{};
        for (size_t i = 0; i < callbacks.size(); ++i) {
            if (!callbacks[i]) return false;
            native_bridge::Bytes bytes;
            // Registrar retains the exact script name in nonvolatile RDI.
            if (i == 0) bytes.add({0x4c, 0x8b, 0xc7});
            bytes.absolute(0, callbacks[i]); bytes.add({0xff, 0xe0});
            bridges[i] = code.function(bytes);
        }
        const auto& profile = client_system_profile::profiles[old ? 1 : 0];
        for (size_t i = 0; i < edits.size(); ++i) {
            const auto& site = profile.sites[i];
            auto& edit = edits[i];
            edit.rva = site.rva; edit.size = site.size;
            edit.original = edit.replacement = site.original;
            if (site.kind < 3) {
                const auto delta = static_cast<intptr_t>(bridges[site.kind]) - static_cast<intptr_t>(image + site.rva + 5);
                if (delta < INT32_MIN || delta > INT32_MAX) return false;
                const auto relative = static_cast<int32_t>(delta);
                std::memcpy(edit.replacement.data() + 1, &relative, 4);
            } else {
                // Unsigned comparison still rejects negatives, including -1.
                // Update the native error's displayed bound at the same time.
                edit.replacement[2] = client_systems::capacity - 1;
            }
        }
        for (size_t i = 0; i < ranges.size(); ++i) {
            const auto& range = profile.ranges[i];
            ranges[i] = {image + range.rva, image + range.rva + range.size};
        }
        return prepared = weapon_patch::Transaction::valid(edits) && code.seal();
    }
    template<class Read> bool capture(Read& read) {
        if (!prepared) return false;
        const auto& profile = client_system_profile::profiles[legacy ? 1 : 0];
        std::array<unsigned char, 256> bytes{};
        for (const auto& range : profile.ranges) {
            for (uint32_t offset = 0; offset < range.size;) {
                const auto count = std::min<size_t>(bytes.size(), range.size - offset);
                if (!read(range.rva + offset, bytes.data(), count) ||
                    std::memcmp(bytes.data(), profile.bytes.data() + range.offset + offset, count)) {
                    failed_rva = range.rva + offset; return false;
                }
                offset += static_cast<uint32_t>(count);
            }
        }
        failed_rva = 0; return true;
    }
    bool quiescent(native_compat::PausedThreads& threads) const {
        return prepared && threads.outside(ranges, true);
    }
};
}
