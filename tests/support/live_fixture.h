#pragma once

#include "windows/ntfs/inventory.h"
#include <filesystem>
#include <stdexcept>

namespace test {
inline constexpr wchar_t live_fixture_root[] = L"D:\\libwinsearch-fixture";

inline bool live_requested() {
    wchar_t drive[2]{};
    return GetEnvironmentVariableW(L"FFSSW_TEST_NTFS_DRIVE", drive, 2) == 1 && drive[0] == L'D';
}

inline bool live_root_is_directory() {
    const auto attributes = GetFileAttributesW(live_fixture_root);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

struct LiveFixture {
    std::filesystem::path path;

    explicit LiveFixture(const wchar_t *prefix)
        : path(std::filesystem::path(live_fixture_root) /
               (std::wstring(prefix) + L"-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()))) {
        if (!live_requested() || !live_root_is_directory() ||
            !std::filesystem::create_directory(path))
            throw std::runtime_error("cannot create an owned directory in the D: fixture root");
    }

    LiveFixture(const LiveFixture &) = delete;
    LiveFixture &operator=(const LiveFixture &) = delete;
    ~LiveFixture() {
        std::error_code error;
        if (live_root_is_directory())
            std::filesystem::remove_all(path, error);
    }
};
}
