#pragma once
#include "windows/resources.h"
#include <sddl.h>
#include <cstddef>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace test {
struct PrivateCacheDirectory {
    std::filesystem::path path;

    explicit PrivateCacheDirectory(
        const std::wstring &prefix,
        const std::filesystem::path &parent = std::filesystem::current_path()) {
        HANDLE raw_token{};
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw_token))
            throw std::runtime_error("opening the test token failed");
        auto token = ffssw::windows::own_file(raw_token);
        DWORD size{};
        GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
        std::vector<std::byte> data(size);
        if (!GetTokenInformation(token.get(), TokenUser, data.data(), size, &size))
            throw std::runtime_error("reading the test token failed");
        LPWSTR sid{};
        if (!ConvertSidToStringSidW(
                reinterpret_cast<TOKEN_USER *>(data.data())->User.Sid, &sid))
            throw std::runtime_error("converting the test token SID failed");
        ffssw::windows::LocalAllocation sid_owner{sid};
        // Elevated tokens can default to a group owner. Use the process user.
        const auto sddl = L"O:" + std::wstring(sid) + L"D:P(A;OICI;FA;;;" + sid + L")";
        PSECURITY_DESCRIPTOR descriptor{};
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
            throw std::runtime_error("creating the private cache DACL failed");
        ffssw::windows::LocalAllocation descriptor_owner{descriptor};
        SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
        path = parent / (prefix + std::to_wstring(GetCurrentProcessId()));
        if (!CreateDirectoryW(path.c_str(), &attributes))
            throw std::runtime_error("creating the private cache directory failed");
    }

    PrivateCacheDirectory(const PrivateCacheDirectory &) = delete;
    PrivateCacheDirectory &operator=(const PrivateCacheDirectory &) = delete;
    ~PrivateCacheDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};
}
