#include "lua_errors.hpp"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int main() {
    try {
        std::array<unsigned char, 8192> memory{};
        constexpr uintptr_t vm = 0x100, stack = 0x300, text = 0x500;
        const auto write = [&](uintptr_t address, const auto& value) { memcpy(memory.data() + address, &value, sizeof(value)); };
        unsigned reads{};
        const auto read = [&](uintptr_t address, void* destination, size_t count) {
            ++reads;
            if (address > memory.size() || count > memory.size() - address) return false;
            memcpy(destination, memory.data() + address, count);
            return true;
        };
        check(lua_errors::capture(0, 0, read).kind == lua_errors::Kind::none && reads == 0,
            "Successful Lua calls performed unnecessary VM reads");
        write(vm + 0x48, stack + 16); write(vm + 0x60, stack);
        write(stack, lua_errors::Object{4, 0, text});
        const std::string message = "attempt to index global 'missing' (a nil value)\nstack traceback:\n\tui/test.lua:19";
        const uint64_t flagged_size = message.size() | 0xc000000000000000ull;
        write(text + 8, flagged_size);
        memcpy(memory.data() + text + 0x14, message.data(), message.size());
        const auto original = memory;
        auto captured = lua_errors::capture(-100, vm, read);
        check(captured.kind == lua_errors::Kind::string && captured.result == -100 && !captured.truncated &&
            std::string(captured.message.data(), captured.length) == message, "Lua error/traceback capture or status changed");
        check(memory == original, "Diagnostic modified the VM or error object");
        write(text + 8, uint64_t{6000});
        memset(memory.data() + text + 0x14, 'x', 6000);
        captured = lua_errors::capture(-300, vm, read);
        check(captured.result == -300 && captured.truncated && captured.length == lua_errors::message_capacity - 1 &&
            captured.message.back() == 0, "Long error was not bounded/terminated");
        write(text + 8, uint64_t{3});
        memcpy(memory.data() + text + 0x14, "a\0b", 3);
        captured = lua_errors::capture(-100, vm, read);
        check(std::string(captured.message.data(), captured.length) == "a?b", "Embedded NUL hid remaining captured text");
        write(stack, lua_errors::Object{3, 0, 0x3f800000});
        captured = lua_errors::capture(-100, vm, read);
        check(captured.kind == lua_errors::Kind::nonstring && captured.object_type == 3 && captured.length == 0,
            "Non-string error was coerced or read as a pointer");
        write(stack, lua_errors::Object{4, 0, std::numeric_limits<uintptr_t>::max() - 8});
        check(lua_errors::capture(-100, vm, read).kind == lua_errors::Kind::unreadable, "Overflowing string pointer accepted");
        write(vm + 0x48, stack);
        check(lua_errors::capture(-100, vm, read).kind == lua_errors::Kind::unreadable, "Empty API stack read a preceding object");
        write(vm + 0x48, stack + 17);
        check(lua_errors::capture(-100, vm, read).kind == lua_errors::Kind::unreadable, "Misaligned API stack was accepted");
        check(lua_errors::capture(-100, std::numeric_limits<uintptr_t>::max() - 4, read).kind == lua_errors::Kind::unreadable,
            "Overflowing VM pointer accepted");
        const auto unavailable = [](uintptr_t, void*, size_t) { return false; };
        check(lua_errors::capture(-100, vm, unavailable).kind == lua_errors::Kind::unreadable, "Failed native read was hidden");
        std::cout << "Lua error diagnostics preserve VM/status and bound string, traceback, non-string and invalid-pointer capture.\n";
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
