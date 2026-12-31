#pragma once
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#endif
#include <cwchar>
#include <filesystem>
#include <string>
#include <string_view>

// Wine/Proton and Windows long-path, UTF-8 logging, and modal error helpers.
namespace win_paths {

inline constexpr bool is_ascii_drive(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}

// Non-throwing UTF-8 path conversion. Never calls std::filesystem::path::string(),
// which converts to CP_ACP and throws std::system_error -> std::terminate() in
// MSVC STL when a Wine Z:\home\<user>\... path contains characters outside CP_ACP.
inline std::string utf8(const std::filesystem::path& p) noexcept {
    try {
        const auto u8 = p.u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    } catch (...) {
        try {
            const auto& wide = p.native();
            if (wide.empty()) return {};
            const int needed = WideCharToMultiByte(
                CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                nullptr, 0, nullptr, nullptr);
            if (needed <= 0) return {};
            std::string fallback(static_cast<size_t>(needed), '\0');
            const int written = WideCharToMultiByte(
                CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                fallback.data(), needed, nullptr, nullptr);
            if (written <= 0) return {};
            fallback.resize(static_cast<size_t>(written));
            return fallback;
        } catch (...) {
            return {};
        }
    }
}

namespace detail {

inline bool is_drive_rooted(std::wstring_view s) noexcept {
    return s.size() >= 3 && is_ascii_drive(s[0]) && s[1] == L':' && s[2] == L'\\';
}

inline bool is_unc_rooted(std::wstring_view s) noexcept {
    return s.size() >= 3 && s[0] == L'\\' && s[1] == L'\\' &&
           s[2] != L'\\' && s[2] != L'?' && s[2] != L'.';
}

inline bool has_dot_segments(std::wstring_view s) noexcept {
    if (s == L"." || s == L".." || s.starts_with(L".\\") || s.starts_with(L"..\\")) return true;
    if (s.find(L"\\.\\") != std::wstring_view::npos || s.find(L"\\..\\") != std::wstring_view::npos) return true;
    if (s.ends_with(L"\\.") || s.ends_with(L"\\..")) return true;
    return false;
}

inline std::wstring resolve_full_path(const std::wstring& input) {
    const DWORD needed = GetFullPathNameW(input.c_str(), 0, nullptr, nullptr);
    if (needed == 0) return {};
    std::wstring resolved(static_cast<size_t>(needed), L'\0');
    const DWORD written = GetFullPathNameW(input.c_str(), needed, resolved.data(), nullptr);
    if (written == 0 || written >= needed) return {};
    resolved.resize(static_cast<size_t>(written));
    return resolved;
}

} // namespace detail

// Normalizes slashes, converts NT \??\ DOS/UNC prefixes for Win32 callers, and
// applies extended-length \\?\ or \\?\UNC\ prefixes for paths >= MAX_PATH - 12
// after canonicalizing any relative or ./.. segments.
inline std::wstring extended_wpath(std::wstring_view raw) {
    if (raw.empty()) return {};
    std::wstring norm(raw);
    for (auto& ch : norm) {
        if (ch == L'/') ch = L'\\';
    }

    if (norm.starts_with(L"\\\\?\\") || norm.starts_with(L"\\\\.\\")) {
        return norm;
    }

    if (norm.size() >= 8 && _wcsnicmp(norm.data(), L"\\??\\UNC\\", 8) == 0) {
        std::wstring unc_tail = norm.substr(8);
        if (detail::has_dot_segments(unc_tail)) {
            std::wstring as_unc = L"\\\\" + unc_tail;
            if (auto resolved = detail::resolve_full_path(as_unc); detail::is_unc_rooted(resolved)) {
                return L"\\\\?\\UNC\\" + resolved.substr(2);
            }
        }
        return L"\\\\?\\UNC\\" + unc_tail;
    }

    if (norm.size() >= 6 && norm.starts_with(L"\\??\\") &&
        is_ascii_drive(norm[4]) && norm[5] == L':' &&
        (norm.size() == 6 || norm[6] == L'\\')) {
        norm.erase(0, 4);
    }

    constexpr size_t threshold = MAX_PATH - 12; // 248: CreateDirectoryW & 8.3 reserve limit
    const bool rooted = detail::is_drive_rooted(norm) || detail::is_unc_rooted(norm);
    if (norm.size() >= threshold) {
        if (!rooted || detail::has_dot_segments(norm)) {
            if (auto resolved = detail::resolve_full_path(norm); !resolved.empty()) {
                norm = std::move(resolved);
            }
        }
    } else if (!rooted) {
        if (auto resolved = detail::resolve_full_path(norm); resolved.size() >= threshold) {
            norm = std::move(resolved);
        }
    }

    if (norm.size() >= threshold) {
        if (detail::is_drive_rooted(norm)) {
            return L"\\\\?\\" + norm;
        }
        if (detail::is_unc_rooted(norm)) {
            return L"\\\\?\\UNC\\" + norm.substr(2);
        }
    }
    return norm;
}

inline std::filesystem::path extended(const std::filesystem::path& p) {
    return std::filesystem::path(extended_wpath(p.native()));
}

inline bool is_wine() noexcept {
    static const bool cached = []() noexcept {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        return ntdll != nullptr && GetProcAddress(ntdll, "wine_get_version") != nullptr;
    }();
    return cached;
}

inline HWND process_window() noexcept {
    struct Search {
        DWORD pid;
        HWND found;
        static BOOL CALLBACK visit(HWND hwnd, LPARAM lparam) noexcept {
            auto* s = reinterpret_cast<Search*>(lparam);
            DWORD window_pid = 0;
            GetWindowThreadProcessId(hwnd, &window_pid);
            if (window_pid == s->pid && IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == nullptr) {
                s->found = hwnd;
                return FALSE;
            }
            return TRUE;
        }
    } search{GetCurrentProcessId(), nullptr};
    EnumWindows(&Search::visit, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

// On Wine/Proton, MB_TASKMODAL with a null owner deadlocks or crashes fullscreen
// DXVK / Gamescope / Wayland sessions. Bind to the process top-level HWND (or
// omit MB_TASKMODAL if no window exists yet).
inline void show_error_box(const char* text, const char* caption) noexcept {
    const char* safe_text = text ? text : "";
    const char* safe_caption = caption ? caption : "BO3 Workshop Stack";
    if (is_wine()) {
        const HWND owner = process_window();
        MessageBoxA(owner, safe_text, safe_caption, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    } else {
        MessageBoxA(nullptr, safe_text, safe_caption, MB_OK | MB_ICONERROR | MB_TASKMODAL | MB_SETFOREGROUND);
    }
}

inline void show_error_box(const std::string& text, const char* caption) noexcept {
    show_error_box(text.c_str(), caption);
}

} // namespace win_paths
