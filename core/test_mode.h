#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>

#include "utf.h"

// An environment variable as UTF-8, or empty.
inline std::string EnvValue(const wchar_t* name) {
#ifdef _WIN32
    wchar_t* value = nullptr;
    size_t size = 0;
    if (_wdupenv_s(&value, &size, name) != 0 || !value)
        return {};
    const std::string out = Utf8FromWide(value);
    free(value);
    return out;
#else
    const char* value = std::getenv(Utf8FromWide(name).c_str());
    return value ? value : "";
#endif
}

// SYNCPLAY_TEST=1, set before anything else runs: loopback only (no firewall prompt), no real
// router, no meeting servers, and files go to SYNCPLAY_DATA_DIR (or the current folder).
inline bool TestMode() {
    static const bool on = [] {
        const std::string value = EnvValue(L"SYNCPLAY_TEST");
        return !value.empty() && value != "0";
    }();
    return on;
}

// Where 2.x keeps what is its own; the same folder as Settings::dataDir(). Never 1.x's
// %APPDATA%\SyncPlay: both may be installed.
inline std::filesystem::path DataFolder() {
    std::error_code ec;
    std::filesystem::path dir = PathFromUtf8(EnvValue(L"SYNCPLAY_DATA_DIR"));
    if (dir.empty() && TestMode())
        dir = std::filesystem::temp_directory_path(ec) / "SyncPlay2-test";
    if (dir.empty()) {
#ifdef _WIN32
        const std::string base = EnvValue(L"APPDATA");
#else
        const std::string base = EnvValue(L"HOME");
#endif
        dir = (base.empty() ? std::filesystem::current_path(ec) : PathFromUtf8(base)) / "SyncPlay2";
    }
    std::filesystem::create_directories(dir, ec);
    return dir;
}

inline std::filesystem::path TestFolder(const char* name) {
    const std::string base = EnvValue(L"SYNCPLAY_DATA_DIR");
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::absolute(PathFromUtf8(base) / name, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}
