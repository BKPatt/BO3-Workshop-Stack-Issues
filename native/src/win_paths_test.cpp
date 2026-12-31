#include "win_paths.hpp"
#include "build_identity.hpp"
#include "foreign_detour.hpp"
#include "fx_capacity.hpp"
#include "bg_cache_capacity.hpp"
#include "xpak_slots.hpp"
#include "zone_expansion.hpp"
#include "image_capacity_storage.hpp"
#include "model_mesh_mesh_storage.hpp"
#include "stream_file_storage.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

struct WineFakeOs {
    struct Region {
        uintptr_t begin, end;
        DWORD state;
    };
    std::vector<Region> regions;

    bool query(uintptr_t address, MEMORY_BASIC_INFORMATION& info) const noexcept {
        for (const auto& r : regions) {
            if (address >= r.begin && address < r.end) {
                const uintptr_t page = address & ~uintptr_t{0xfff};
                info = {};
                info.BaseAddress = reinterpret_cast<void*>(page);
                info.RegionSize = r.end - page;
                info.State = r.state;
                return true;
            }
        }
        return false;
    }

    bool available(uintptr_t at, size_t bytes) const noexcept {
        const uintptr_t end = at + ((bytes + 0xfff) & ~size_t{0xfff});
        for (const auto& r : regions) {
            if (at >= r.begin && end <= r.end && r.state == MEM_FREE) return true;
        }
        return false;
    }

    void* fixed(uintptr_t at, size_t bytes, DWORD) const noexcept {
        if ((at % near_memory::granularity) != 0 || !available(at, bytes)) return nullptr;
        return reinterpret_cast<void*>(at);
    }

    void* bounded(uintptr_t lowest, uintptr_t highest_end, size_t bytes, DWORD) const noexcept {
        const size_t span = (bytes + 0xfff) & ~size_t{0xfff};
        for (uintptr_t at = lowest; at + span - 1 <= highest_end; at += near_memory::granularity) {
            if (available(at, bytes)) return reinterpret_cast<void*>(at);
        }
        return nullptr;
    }

    void release(void*) const noexcept {}
};

void test_utf8_and_basename() {
    const std::filesystem::path ascii(L"Z:\\home\\deck\\.local\\share\\Steam\\BlackOps3.exe");
    check(win_paths::utf8(ascii) == "Z:\\home\\deck\\.local\\share\\Steam\\BlackOps3.exe",
          "ASCII UTF-8 conversion mismatch");

    // Non-ASCII characters across Japanese, Cyrillic, and accented Latin that fail CP_ACP path::string().
    const std::u8string expected_u8 =
        u8"Z:\\home\\\u65e5\u672c\u8a9e_\u041a\u0438\u0440\u0438\u043b\u043b\u0438\u0446\u0430_\u00c9milie\\Steam\\BlackOps3.exe";
    const std::wstring wide_unicode =
        L"Z:\\home\\\u65e5\u672c\u8a9e_\u041a\u0438\u0440\u0438\u043b\u043b\u0438\u0446\u0430_\u00c9milie\\Steam\\BlackOps3.exe";
    const std::string actual_utf8 = win_paths::utf8(std::filesystem::path(wide_unicode));
    const std::string expected_utf8(reinterpret_cast<const char*>(expected_u8.data()), expected_u8.size());
    check(actual_utf8 == expected_utf8, "Unicode UTF-8 path conversion mismatch");

    // Even an unpaired UTF-16 surrogate must not throw from win_paths::utf8 (noexcept).
    std::wstring unpaired = L"Z:\\home\\bad_";
    unpaired.push_back(static_cast<wchar_t>(0xD800));
    unpaired += L"\\BlackOps3.exe";
    const std::string safe_unpaired = win_paths::utf8(std::filesystem::path(unpaired));
    check(!safe_unpaired.empty() && safe_unpaired.find("BlackOps3.exe") != std::string::npos,
          "Unpaired UTF-16 surrogate threw or returned empty diagnostic");

    // foreign_detour::basename handles both backslashes and forward slashes.
    check(foreign_detour::basename("Z:\\home\\deck\\plugins\\mod.dll") == "mod.dll",
          "foreign_detour::basename failed on backslash path");
    check(foreign_detour::basename("Z:/home/deck/plugins/mod.dll") == "mod.dll",
          "foreign_detour::basename failed on forward-slash path");
    check(foreign_detour::basename("Z:\\home\\deck/mixed/overlay.dll") == "overlay.dll",
          "foreign_detour::basename failed on mixed-slash path");
    check(foreign_detour::basename("standalone.dll") == "standalone.dll",
          "foreign_detour::basename failed on bare filename");
}

void test_extended_wpath() {
    check(win_paths::extended_wpath(L"").empty(), "Empty path should remain empty");
    check(win_paths::extended_wpath(L"C:/Games/BO3/BlackOps3.exe") == L"C:\\Games\\BO3\\BlackOps3.exe",
          "Short path slash normalization failed");
    check(win_paths::extended_wpath(L"\\\\?\\C:\\Already\\Extended.exe") == L"\\\\?\\C:\\Already\\Extended.exe",
          "Existing \\\\?\\ prefix not preserved");
    check(win_paths::extended_wpath(L"\\\\.\\Pipe\\BO3Stack") == L"\\\\.\\Pipe\\BO3Stack",
          "Existing \\\\.\\ device prefix not preserved");

    // NT \??\ DOS and UNC paths.
    check(win_paths::extended_wpath(L"\\??\\Z:/home/deck/BlackOps3.exe") == L"Z:\\home\\deck\\BlackOps3.exe",
          "Short \\??\\Z: path did not strip NT prefix");
    check(win_paths::extended_wpath(L"\\??\\unc\\nas\\share/BO3/BlackOps3.exe") ==
          L"\\\\?\\UNC\\nas\\share\\BO3\\BlackOps3.exe",
          "NT \\??\\UNC\\ path did not convert to \\\\?\\UNC\\");

    const std::wstring long_tail(280, L'a');
    const std::wstring long_dos = L"Z:\\home\\deck\\" + long_tail + L"\\BlackOps3.exe";
    check(win_paths::extended_wpath(long_dos) == L"\\\\?\\" + long_dos,
          "Long DOS path did not acquire \\\\?\\ prefix");
    check(win_paths::extended_wpath(L"\\??\\" + long_dos) == L"\\\\?\\" + long_dos,
          "Long \\??\\Z: path did not convert to \\\\?\\Z:");

    const std::wstring long_unc = L"\\\\server\\share\\" + long_tail + L"\\BlackOps3.exe";
    check(win_paths::extended_wpath(long_unc) ==
          L"\\\\?\\UNC\\server\\share\\" + long_tail + L"\\BlackOps3.exe",
          "Long UNC path did not convert to \\\\?\\UNC\\");

    // Long path containing ".." must canonicalize ".." before prepending \\?\.
    const std::wstring dotted_long = L"C:\\steam\\unused_segment\\..\\" + long_tail + L"\\BlackOps3.exe";
    const std::wstring resolved_dotted = win_paths::extended_wpath(dotted_long);
    check(resolved_dotted == L"\\\\?\\C:\\steam\\" + long_tail + L"\\BlackOps3.exe",
          "Long path with .. segment was not canonicalized before prepending \\\\?\\");
}

void test_long_path_sha256() {
    wchar_t temp_buf[MAX_PATH]{};
    const DWORD temp_len = GetTempPathW(MAX_PATH, temp_buf);
    check(temp_len > 0 && temp_len < MAX_PATH, "GetTempPathW failed");

    const std::wstring root = std::wstring(temp_buf) + L"bo3_track3_longpath_" +
        std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());

    std::vector<std::wstring> created_dirs;
    struct Cleanup {
        std::wstring file_ext;
        std::vector<std::wstring>& dirs;
        ~Cleanup() noexcept {
            if (!file_ext.empty()) DeleteFileW(file_ext.c_str());
            for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) {
                RemoveDirectoryW(it->c_str());
            }
        }
    };

    std::wstring current = root;
    const std::wstring segment(65, L'x');
    std::wstring target_file;
    Cleanup cleanup{L"", created_dirs};

    check(CreateDirectoryW(win_paths::extended_wpath(current).c_str(), nullptr) != FALSE,
          "Failed to create root temp directory");
    created_dirs.push_back(win_paths::extended_wpath(current));

    // Nest 5 levels of 65-char segments so total path exceeds 350 chars (> 300 > MAX_PATH).
    for (int depth = 0; depth < 5; ++depth) {
        current += L"\\" + segment + L"_" + std::to_wstring(depth);
        const std::wstring ext_dir = win_paths::extended_wpath(current);
        check(CreateDirectoryW(ext_dir.c_str(), nullptr) != FALSE,
              "Failed to create nested >MAX_PATH directory");
        created_dirs.push_back(ext_dir);
    }

    target_file = current + L"\\\u65e5\u672c\u8a9e_BlackOps3_test.bin";
    check(target_file.size() > 320, "Constructed test path did not exceed 300 characters");
    cleanup.file_ext = win_paths::extended_wpath(target_file);

    std::vector<unsigned char> payload(150000);
    for (size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<unsigned char>((i * 131 + 17) & 0xff);
    }

    {
        const HANDLE h = CreateFileW(cleanup.file_ext.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                     nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        check(h != INVALID_HANDLE_VALUE, "Failed to create >300-char test file");
        DWORD written = 0;
        const BOOL ok = WriteFile(h, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
        CloseHandle(h);
        check(ok != FALSE && written == payload.size(), "Failed to write >300-char test file");
    }

    // Also hold an open handle with write-share while hashing (simulating a running launcher/exe).
    const HANDLE shared_open = CreateFileW(
        cleanup.file_ext.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(shared_open != INVALID_HANDLE_VALUE, "Failed to reopen >300-char file with shared write");

    // Pass the raw unprefixed >320-char path directly to build_identity::sha256!
    const std::string expected = build_identity::sha256(std::span<const unsigned char>(payload));
    const std::string observed = build_identity::sha256(std::filesystem::path(target_file));
    CloseHandle(shared_open);

    check(!expected.empty() && observed == expected,
          "build_identity::sha256 failed on unprefixed >300-char Unicode path");
}

void test_wine_below_image_allocators() {
    constexpr uintptr_t wine_image = 0x140000000ull;

    // Simulate Wine/Proton at 0x140000000 where [0x140000000, 0x1c0000000) is full
    // and [0x100000000, 0x140000000) below the image is free.
    WineFakeOs os;
    os.regions = {
        {0x00010000ull, 0x100000000ull, MEM_COMMIT},
        {0x100000000ull, wine_image, MEM_FREE},
        {wine_image, wine_image + 0x80000000ull, MEM_COMMIT},
    };

    // 1. fx_capacity
    {
        fx_capacity::State fx;
        check(fx.prepare_with(os, wine_image), "fx_capacity::State::prepare_with failed on Wine below-image layout");
        const auto at = reinterpret_cast<uintptr_t>(fx.storage);
        check(at >= 0x100000000ull && at + fx_capacity::storage_size <= wine_image,
              "fx_capacity storage was not placed below image");
        for (const auto& site : fx_capacity::relocations) {
            const auto origin = static_cast<int64_t>(
                wine_image + (site.relative ? uintptr_t{site.rva} + 7 : fx_capacity::original_root));
            const auto target = static_cast<int64_t>(at + site.storage_offset);
            check(target - origin >= INT32_MIN && target - origin <= INT32_MAX,
                  "fx_capacity relocation out of signed 32-bit reach");
        }
    }

    // 2. image_capacity::Storage
    {
        const auto* tables = image_capacity::Storage::allocate_tables_with(os, wine_image);
        const auto at = reinterpret_cast<uintptr_t>(tables);
        check(tables != nullptr && at >= 0x100000000ull && at + image_capacity::storage_bytes <= wine_image,
              "image_capacity::Storage::allocate_tables_with failed on Wine below-image layout");
        // Verify signed 32-bit reach from both image base and max RVA in BO3 image (~508 MiB = 0x1fc00000).
        const int64_t min_delta = static_cast<int64_t>(at) - static_cast<int64_t>(wine_image + 0x1fc00000ull);
        const int64_t max_delta = static_cast<int64_t>(at + image_capacity::storage_bytes) - static_cast<int64_t>(wine_image);
        check(min_delta >= INT32_MIN && max_delta <= INT32_MAX,
              "image_capacity below-image tables exceeded signed 32-bit reach");
    }

    // 3. model_mesh_mesh_storage::Storage
    {
        const auto* tables = model_mesh_mesh_storage::Storage::allocate_tables_with(os, wine_image);
        const auto at = reinterpret_cast<uintptr_t>(tables);
        check(tables != nullptr && at >= 0x100000000ull &&
              at + model_mesh_mesh_storage::Storage::rounded_table_bytes <= wine_image,
              "model_mesh_mesh_storage::Storage::allocate_tables_with failed on Wine below-image layout");
        const int64_t min_delta = static_cast<int64_t>(at) - static_cast<int64_t>(wine_image + 0x1fc00000ull);
        const int64_t max_delta = static_cast<int64_t>(at + model_mesh_mesh_storage::Storage::rounded_table_bytes) -
            static_cast<int64_t>(wine_image);
        check(min_delta >= INT32_MIN && max_delta <= INT32_MAX,
              "model_mesh_mesh_storage below-image tables exceeded signed 32-bit reach");
    }

    // 4. stream_file_storage::Storage above-image fallbacks (> original_ required by pointer `<` iterators):
    //    (a) above +0x70000000 in [+0x70000000, +0x7e000000)
    //    (b) immediately after BlackOps3.exe in [0x15d75c000, 0x160000000)
    {
        WineFakeOs high_gap_os;
        high_gap_os.regions = {
            {wine_image, wine_image + 0x70000000ull, MEM_COMMIT},
            {wine_image + 0x70000000ull, wine_image + 0x7e000000ull, MEM_FREE},
        };
        const auto* high_extra = stream_file_storage::Storage::allocate_extra_with(high_gap_os, wine_image);
        const auto high_at = reinterpret_cast<uintptr_t>(high_extra);
        check(high_extra != nullptr &&
              high_at >= wine_image + 0x70000000ull &&
              high_at + stream_file_storage::Storage::extra_bytes <= wine_image + 0x7e000000ull &&
              high_at > wine_image + stream_file_storage::records_rva,
              "stream_file_storage failed above-+0x70000000 Wine fallback");

        WineFakeOs post_image_gap_os;
        post_image_gap_os.regions = {
            {wine_image, 0x15d75c000ull, MEM_COMMIT},
            {0x15d75c000ull, 0x160000000ull, MEM_FREE},
            {0x160000000ull, wine_image + 0x80000000ull, MEM_COMMIT},
        };
        const auto* gap_extra = stream_file_storage::Storage::allocate_extra_with(post_image_gap_os, wine_image);
        const auto gap_at = reinterpret_cast<uintptr_t>(gap_extra);
        check(gap_extra != nullptr &&
              gap_at >= 0x15d760000ull &&
              gap_at + stream_file_storage::Storage::extra_bytes <= 0x160000000ull &&
              gap_at > wine_image + stream_file_storage::records_rva,
              "stream_file_storage failed post-BlackOps3.exe 0x15d75c000..0x160000000 gap fallback");
    }

    // Smoke-check runtime Wine & window detection helpers.
    const bool wine = win_paths::is_wine();
    (void)wine;
    const HWND hwnd = win_paths::process_window();
    (void)hwnd;
}

} // namespace

int main() {
    try {
        test_utf8_and_basename();
        test_extended_wpath();
        test_long_path_sha256();
        test_wine_below_image_allocators();
        std::cout << "win_paths UTF-8, >MAX_PATH SHA-256, and Wine 0x140000000 below-image capacity tests passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << "\n";
        return 1;
    }
}
