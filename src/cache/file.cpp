#include "file.h"
#include "windows/resources.h"
#include <aclapi.h>
#include <atomic>
namespace ffssw::cache {
std::expected<void, Error> write(std::span<const std::byte> bytes, FileIo &io) {
    struct Guard {
        FileIo &io;
        ~Guard() { io.cleanup(); }
    } guard{io};
    if (auto r = io.begin(); !r)
        return r;
    while (!bytes.empty()) {
        auto n = io.write(bytes);
        if (!n || !*n || *n > bytes.size())
            return std::unexpected(Error::io);
        bytes = bytes.subspan(*n);
    }
    if (auto r = io.flush(); !r)
        return r;
    return io.replace();
}
namespace {
bool private_directory(HANDLE borrowed) {
    HANDLE raw_token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw_token))
        return false;
    auto token = windows::own_file(raw_token);
    DWORD size{};
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    std::vector<std::byte> data(size);
    if (!GetTokenInformation(token.get(), TokenUser, data.data(), size, &size))
        return false;
    auto sid = reinterpret_cast<TOKEN_USER *>(data.data())->User.Sid;
    PSID owner{};
    PACL acl{};
    PSECURITY_DESCRIPTOR sd{};
    if (GetSecurityInfo(borrowed, SE_FILE_OBJECT,
                        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                        &owner, nullptr, &acl, nullptr, &sd) != ERROR_SUCCESS)
        return false;
    windows::LocalAllocation descriptor{sd};
    if (!owner || !EqualSid(owner, sid) || !acl || !acl->AceCount)
        return false;
    for (DWORD i = 0; i < acl->AceCount; ++i) {
        void *raw{};
        if (!GetAce(acl, i, &raw))
            return false;
        auto ace = static_cast<ACCESS_ALLOWED_ACE *>(raw);
        if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE ||
            !EqualSid(&ace->SidStart, sid))
            return false;
    }
    return true;
}
class Native final : public FileIo {
    std::filesystem::path target_, temporary_;
    std::vector<windows::FileHandle> directories_;
    windows::FileHandle file_;
    SaveProbe probe_;
    void *context_;

    bool fails(SaveStep step, const std::filesystem::path &path) const {
        return probe_ && probe_(step, path, context_);
    }

  public:
    explicit Native(std::filesystem::path target, SaveProbe probe = nullptr,
                    void *context = nullptr)
        : target_(target.lexically_normal()), probe_(probe), context_(context) {}
    ~Native() override { cleanup(); }
    std::expected<void, Error> prepare() {
        // Pin every ancestor against rename/deletion and reject all reparse
        // points.
        if (!target_.is_absolute() ||
            target_.root_name().wstring().size() != 2 ||
            target_.filename().empty() || target_.filename() == L"." ||
            target_.filename() == L".." ||
            target_.filename().wstring().find_first_of(L":*?<>|\"") !=
                std::wstring::npos)
            return std::unexpected(Error::unsafe_location);
        auto type = GetDriveTypeW(target_.root_path().c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
            return std::unexpected(Error::unsafe_location);
        auto parent = target_.parent_path().lexically_normal();
        std::filesystem::path walk = parent.root_path();
        auto pin = [&](const std::filesystem::path &p) {
            auto directory = windows::own_file(CreateFileW(
                p.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                nullptr));
            if (!directory)
                return false;
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(directory.get(), &info) ||
                !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                return false;
            directories_.push_back(std::move(directory));
            return true;
        };
        if (!pin(walk))
            return std::unexpected(Error::unsafe_location);
        for (const auto &part : parent.relative_path()) {
            walk /= part;
            if (!pin(walk))
                return std::unexpected(Error::unsafe_location);
        }
        if (!private_directory(directories_.back().get()))
            return std::unexpected(Error::unsafe_location);
        auto attr = GetFileAttributesW(target_.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES &&
            (attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
            return std::unexpected(Error::unsafe_location);
        return {};
    }
    std::expected<void, Error> begin() override {
        if (auto result = prepare(); !result)
            return result;
        auto parent = target_.parent_path().lexically_normal();
        {
            auto existing = windows::own_file(CreateFileW(
                target_.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (existing) {
                BY_HANDLE_FILE_INFORMATION info{};
                if (!GetFileInformationByHandle(existing.get(), &info) ||
                    info.nNumberOfLinks != 1 ||
                    (info.dwFileAttributes &
                     (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
                    !private_directory(existing.get()))
                    return std::unexpected(Error::unsafe_location);
            } else if (GetLastError() != ERROR_FILE_NOT_FOUND)
                return std::unexpected(Error::io);
        }
        PSECURITY_DESCRIPTOR security{};
        if (GetSecurityInfo(
                directories_.back().get(), SE_FILE_OBJECT,
                OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, nullptr,
                nullptr, nullptr, nullptr, &security) != ERROR_SUCCESS)
            return std::unexpected(Error::unsafe_location);
        windows::LocalAllocation descriptor{security};
        SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), security,
                                       FALSE};
        static std::atomic<uint64_t> sequence{};
        for (int attempt = 0; attempt < 64; ++attempt) {
            auto candidate =
                parent /
                (L".ffssw-" + std::to_wstring(GetCurrentProcessId()) +
                 L"-" + std::to_wstring(GetTickCount64()) + L"-" +
                 std::to_wstring(sequence++) + L".tmp");
            if (fails(SaveStep::allocate_path, candidate))
                return std::unexpected(Error::io);
            auto file = windows::own_file(
                CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, &attributes,
                            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (file) {
                // Arm cleanup only after CREATE_NEW establishes ownership.
                temporary_.swap(candidate);
                file_ = std::move(file);
                if (fails(SaveStep::open, temporary_))
                    return std::unexpected(Error::io);
                return {};
            }
            const auto open_error = GetLastError();
            if (open_error != ERROR_FILE_EXISTS)
                break;
        }
        return std::unexpected(Error::io);
    }
    std::expected<size_t, Error>
    write(std::span<const std::byte> bytes) override {
        DWORD n{};
        if (!WriteFile(file_.get(), bytes.data(),
                       DWORD(std::min<size_t>(bytes.size(), MAXDWORD)), &n,
                       nullptr))
            return std::unexpected(Error::io);
        if (fails(SaveStep::write, temporary_))
            return std::unexpected(Error::io);
        return n;
    }
    std::expected<void, Error> flush() override {
        if (!FlushFileBuffers(file_.get()))
            return std::unexpected(Error::io);
        if (fails(SaveStep::flush, temporary_))
            return std::unexpected(Error::io);
        if (!CloseHandle(file_.get()))
            return std::unexpected(Error::io);
        (void)file_.release();
        return {};
    }
    std::expected<void, Error> replace() override {
        if (fails(SaveStep::replace, temporary_) ||
            !MoveFileExW(temporary_.c_str(), target_.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return std::unexpected(Error::io);
        temporary_.clear();
        return {};
    }
    std::expected<std::vector<std::byte>, Error> read_bytes(size_t limit) {
        if (auto r = prepare(); !r)
            return std::unexpected(r.error());
        file_ = windows::own_file(CreateFileW(target_.c_str(), GENERIC_READ | READ_CONTROL,
                            FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file_)
            return std::unexpected(Error::io);
        BY_HANDLE_FILE_INFORMATION info{};
        LARGE_INTEGER size{};
        if (!GetFileInformationByHandle(file_.get(), &info) ||
            info.dwFileAttributes &
                (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY) ||
            info.nNumberOfLinks != 1 || !private_directory(file_.get()))
            return std::unexpected(Error::unsafe_location);
        if (!GetFileSizeEx(file_.get(), &size) || size.QuadPart < 0 ||
            uint64_t(size.QuadPart) > limit)
            return std::unexpected(Error::too_large);
        std::vector<std::byte> result(size_t(size.QuadPart));
        size_t pos = 0;
        while (pos < result.size()) {
            DWORD got{};
            if (!ReadFile(
                    file_.get(), result.data() + pos,
                    DWORD(std::min<size_t>(result.size() - pos, MAXDWORD)),
                    &got, nullptr) ||
                !got)
                return std::unexpected(Error::io);
            pos += got;
        }
        return result;
    }
    void cleanup() noexcept override {
        file_.reset();
        if (!temporary_.empty()) {
            DeleteFileW(temporary_.c_str());
            temporary_.clear();
        }
    }
};
} // namespace
std::expected<void, Error> write(const std::filesystem::path &path,
                                 std::span<const std::byte> bytes,
                                 SaveProbe probe, void *context) {
    Native io(path, probe, context);
    return write(bytes, io);
}
std::expected<std::vector<std::byte>, Error>
read(const std::filesystem::path &path, size_t limit) {
    Native io(path);
    return io.read_bytes(limit);
}
} // namespace ffssw::cache
