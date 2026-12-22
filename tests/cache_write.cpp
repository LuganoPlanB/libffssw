#include "cache/codec.h"
#include "cache/file.h"
#include <iostream>
#define NOMINMAX
#include <fstream>
#include <windows.h>
#include <sddl.h>
using namespace ffssw;
struct Fake : cache::FileIo {
    std::vector<std::byte> old{std::byte{42}}, temp;
    int fail{};
    bool cleaned{};
    std::expected<void, cache::Error> begin() override { return {}; }
    std::expected<size_t, cache::Error>
    write(std::span<const std::byte> b) override {
        if (fail == 1 && !temp.empty())
            return std::unexpected(cache::Error::io);
        auto n = std::min<size_t>(7, b.size());
        temp.insert(temp.end(), b.begin(), b.begin() + n);
        return n;
    }
    std::expected<void, cache::Error> flush() override {
        if (fail == 2)
            return std::unexpected(cache::Error::io);
        return {};
    }
    std::expected<void, cache::Error> replace() override {
        if (fail == 3)
            return std::unexpected(cache::Error::io);
        old = temp;
        return {};
    }
    void cleanup() noexcept override {
        temp.clear();
        cleaned = true;
    }
};
int native_test() {
    HANDLE token{};
    DWORD size{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return 10;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<std::byte> data(size);
    bool ok =
        GetTokenInformation(token, TokenUser, data.data(), size, &size) != 0;
    CloseHandle(token);
    if (!ok)
        return 11;
    LPWSTR sid{};
    if (!ConvertSidToStringSidW(
            reinterpret_cast<TOKEN_USER *>(data.data())->User.Sid, &sid))
        return 12;
    // Elevated tokens may default to a group owner. Require the process user.
    std::wstring sddl = L"O:" + std::wstring(sid) + L"D:P(A;OICI;FA;;;" + sid + L")";
    LocalFree(sid);
    PSECURITY_DESCRIPTOR sd{};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &sd, nullptr))
        return 13;
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    auto dir = std::filesystem::current_path() /
               (L"cache-write-" + std::to_wstring(GetCurrentProcessId()));
    bool made = CreateDirectoryW(dir.c_str(), &sa) != 0;
    LocalFree(sd);
    if (!made)
        return 14;
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() { std::filesystem::remove_all(p); }
    } cleanup{dir};
    auto path = dir / L"snapshot.bin";
    std::vector bytes{std::byte{1}, std::byte{2}};
    if (!cache::write(path, bytes))
        return 15;
    HANDLE old = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                             nullptr, OPEN_EXISTING, 0, nullptr);
    if (old == INVALID_HANDLE_VALUE)
        return 16;
    auto failed = cache::write(path, std::vector{std::byte{9}});
    CloseHandle(old);
    if (failed)
        return 17;
    std::ifstream input(path, std::ios::binary);
    if (input.get() != 1 || input.get() != 2 || input.get() != EOF)
        return 18;
    input.close();
    if (!cache::write(path, std::vector{std::byte{3}}))
        return 19;
    size_t files = 0;
    for (const auto &e : std::filesystem::directory_iterator(dir))
        ++files;
    if (files != 1)
        return 20;
    return 0;
}
int main() {
    if (int result = native_test()) {
        std::cerr << "native failure " << result << '\n';
        return result;
    }
    for (unsigned count : {0u, 100000u}) {
        CatalogBuilder builder;
        for (unsigned i = 0; i < count; ++i)
            if (!builder.add(0, {1, i, 0},
                             std::u16string(u"name\u03b1") +
                                 char16_t(0x100 + i / 60000) +
                                 char16_t(0x100 + i % 60000)))
                return 1;
        auto s = std::move(builder).freeze();
        if (!s)
            return 2;
        const cache::Binding binding{1, 2, 3, 4};
        const std::vector token{std::byte{5}};
        auto bytes = cache::encode(*s, binding, 6, token);
        auto restored = cache::decode(bytes);
        if (!restored || restored->binding != binding || restored->skipped != 6 || restored->token != token ||
            restored->snapshot.entries().size() != count + 1)
            return 3;
        for (EntryId id = 0; id <= count; ++id)
            if (s->name(id) != restored->snapshot.name(id) ||
                s->entries()[id].identity !=
                    restored->snapshot.entries()[id].identity)
                return 4;
        for (int fail = 0; fail <= 3; ++fail) {
            Fake io;
            io.fail = fail;
            auto r = cache::write(bytes, io);
            if (bool(r) != (fail == 0) || !io.cleaned || !io.temp.empty())
                return 5;
            if (fail && io.old != std::vector{std::byte{42}})
                return 6;
            if (!fail && io.old != bytes)
                return 7;
        }
    }
    std::cout << "empty/100000 roundtrip; short writes; write/flush/replace "
                 "failures preserve prior bytes\n";
}
