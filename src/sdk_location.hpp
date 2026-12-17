#pragma once
#include <cstdlib>
#include <stdexcept>
#include <filesystem>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace hua::sdk {
inline std::filesystem::path executable() {
#ifdef _WIN32
    std::wstring name(32768, L'\0');
    const auto n = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    if (!n || n >= name.size()) return {};
    name.resize(n);
    return name;
#elif defined(__linux__)
    std::error_code ec;
    return std::filesystem::read_symlink("/proc/self/exe", ec);
#else
    return {};
#endif
}

inline std::filesystem::path configured() {
#ifdef _WIN32
    const auto* value = _wgetenv(L"HUA_HOME");
#else
    const auto* value = std::getenv("HUA_HOME");
#endif
    return value && *value ? std::filesystem::path(value) : std::filesystem::path{};
}

// Never search the working directory or PATH for a standard module.
inline std::filesystem::path adjacent(const std::filesystem::path& exe) {
    const auto bin = exe.parent_path();
    if (!exe.is_absolute() || bin.filename() != "bin") return {};
    return bin.parent_path();
}

// Apply once before running user code, never persist this in user/system settings.
// The VM, embedded compiler seed and subprocesses all see the same default.
inline void inherit_home() {
    if (!configured().empty()) return;
    const auto home = adjacent(executable());
    std::error_code ec;
    if (home.empty() || !std::filesystem::is_regular_file(
            std::filesystem::symlink_status(home / "manifest.json", ec))) return;
#ifdef _WIN32
    if (_wputenv_s(L"HUA_HOME", home.c_str()) != 0)
#else
    if (setenv("HUA_HOME", home.c_str(), 1) != 0)
#endif
        throw std::runtime_error("cannot initialize HUA_HOME");
}

inline std::filesystem::path root() {
    auto home = configured();
    return home.empty() ? adjacent(executable()) : home;
}
}
