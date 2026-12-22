#pragma once
#include "ntfs_pipe_transport.h"
#include <sddl.h>
#include <string>
#include <vector>
namespace winsearch::test_pipe {
// Caller frees the result with LocalFree. Never accepts an arbitrary account or SID.
inline PSECURITY_DESCRIPTOR security_descriptor(bool allow_fixture_runner) {
    Handle token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value))
        return nullptr;
    DWORD needed{};
    GetTokenInformation(token.value, TokenUser, nullptr, 0, &needed);
    std::vector<std::byte> data(needed);
    if (!GetTokenInformation(token.value, TokenUser, data.data(), needed, &needed))
        return nullptr;
    wchar_t *sid{};
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(data.data())->User.Sid, &sid))
        return nullptr;
    std::wstring sddl = L"D:P(A;;GA;;;" + std::wstring(sid) + L")";
    LocalFree(sid);
    if (allow_fixture_runner) {
        wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1]{};
        DWORD length = MAX_COMPUTERNAME_LENGTH + 1;
        if (!GetComputerNameW(computer, &length))
            return nullptr;
        std::wstring account = std::wstring(computer) + L"\\CodexSandboxOffline";
        DWORD sid_size{}, domain_size{};
        SID_NAME_USE use{};
        LookupAccountNameW(nullptr, account.c_str(), nullptr, &sid_size, nullptr, &domain_size,
                           &use);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            return nullptr;
        std::vector<std::byte> runner(sid_size);
        std::vector<wchar_t> domain(domain_size);
        if (!LookupAccountNameW(nullptr, account.c_str(), runner.data(), &sid_size, domain.data(),
                                &domain_size, &use) ||
            use != SidTypeUser)
            return nullptr;
        if (!ConvertSidToStringSidW(runner.data(), &sid))
            return nullptr;
        sddl += L"(A;;0x12019B;;;" + std::wstring(sid) + L")";
        LocalFree(sid);
    }
    sddl += L"S:(ML;;NW;;;ME)";
    PSECURITY_DESCRIPTOR descriptor{};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                              &descriptor, nullptr))
        return nullptr;
    return descriptor;
}
} // namespace winsearch::test_pipe
