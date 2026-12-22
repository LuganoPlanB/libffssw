#include "cache/file.h"
#include "support/cache_directory.h"
#include <array>
#include <iostream>
#include <new>

namespace {
namespace fs = std::filesystem;
namespace cache = ffssw::cache;
using cache::SaveStep;
using ffssw::windows::own_file;

struct Failure {
    SaveStep step;
    fs::path target;
    fs::path other_file;
    ffssw::windows::FileHandle blocker;
    unsigned hits{};
};

bool fail_at(SaveStep step, const fs::path &temporary, void *context) {
    auto &failure = *static_cast<Failure *>(context);
    if (failure.step != step)
        return false;
    ++failure.hits;
    if (step == SaveStep::allocate_path) {
        // A name can be claimed by another writer before this save opens it.
        failure.other_file = temporary;
        auto other = own_file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0,
                                          nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!other)
            throw std::runtime_error("creating the competing file failed");
        throw std::bad_alloc{};
    }
    if (step == SaveStep::replace) {
        // Allow every earlier stage and let the actual rename fail.
        failure.blocker = own_file(CreateFileW(
            failure.target.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, 0, nullptr));
        if (!failure.blocker)
            throw std::runtime_error("blocking replacement failed");
        return false;
    }
    return true;
}

DWORD handle_count() {
    DWORD count{};
    if (!GetProcessHandleCount(GetCurrentProcess(), &count))
        throw std::runtime_error("counting handles failed");
    return count;
}

void check_recovery(Failure &failure, test::PrivateCacheDirectory &dir,
                    const std::vector<std::byte> &original) {
    if (!failure.other_file.empty() && !DeleteFileW(failure.other_file.c_str()))
        throw std::runtime_error("allocation failure deleted the competing file");
    {
        auto exclusive = own_file(CreateFileW(failure.target.c_str(), GENERIC_READ, 0,
                                               nullptr, OPEN_EXISTING, 0, nullptr));
        if (!exclusive)
            throw std::runtime_error("checkpoint did not reopen exclusively");
    }
    const auto restored = cache::read(failure.target);
    if (!restored || *restored != original || !cache::decode(*restored))
        throw std::runtime_error("previous checkpoint did not restore");
    {
        auto entry = fs::directory_iterator(dir.path);
        const auto end = fs::directory_iterator{};
        if (entry == end || entry->path() != failure.target || ++entry != end)
            throw std::runtime_error("orphan temporary remained");
    }

    auto renamed = dir.path;
    renamed += L"-renamed";
    fs::rename(dir.path, renamed);
    dir.path.swap(renamed);
    fs::rename(dir.path, renamed);
    dir.path.swap(renamed);
}

void exercise() {
    test::PrivateCacheDirectory dir{L"cache-cleanup-"};
    const auto target = dir.path / L"checkpoint.bin";
    auto snapshot = ffssw::CatalogBuilder{}.freeze();
    if (!snapshot)
        throw std::runtime_error("creating the checkpoint fixture failed");
    const auto original = cache::encode(*snapshot, {1, 2, 3, 4}, 0, std::array{std::byte{5}});
    const auto replacement = cache::encode(*snapshot, {1, 2, 3, 4}, 0, std::array{std::byte{6}});
    if (!cache::write(target, original) || !cache::read(target))
        throw std::runtime_error("seeding the original checkpoint failed");

    for (auto step : {SaveStep::allocate_path, SaveStep::open, SaveStep::write,
                      SaveStep::flush, SaveStep::replace}) {
        for (int attempt = 0; attempt < 8; ++attempt) {
            const auto before = handle_count();
            Failure failure{step, target};
            try {
                const auto result = cache::write(target, replacement, fail_at, &failure);
                if (step == SaveStep::allocate_path || result ||
                    result.error() != cache::Error::io)
                    throw std::runtime_error("save did not report the injected failure");
            } catch (const std::bad_alloc &) {
                if (step != SaveStep::allocate_path)
                    throw;
            }
            if (failure.hits != 1)
                throw std::runtime_error("save did not reach the failure boundary exactly once");
            if (failure.blocker) {
                LARGE_INTEGER size{};
                if (!GetFileSizeEx(failure.blocker.get(), &size))
                    throw std::runtime_error("save closed the borrowed checkpoint blocker");
                failure.blocker.reset();
            }
            if (handle_count() != before)
                throw std::runtime_error("save left a handle open");
            check_recovery(failure, dir, original);
        }
    }
    if (!cache::write(target, replacement) || cache::read(target) != replacement)
        throw std::runtime_error("save did not recover after the failures");
    std::cout << "40 injected failures preserved the checkpoint and released all handles\n";
}
}

int main() {
    try {
        exercise();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
