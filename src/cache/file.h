#pragma once
#include "codec.h"
#include <filesystem>
namespace ffssw::cache {
// Each adapter instance owns one unique sibling. Destruction removes only that
// sibling.
struct FileIo {
    virtual ~FileIo() = default;
    virtual std::expected<void, Error> begin() = 0;
    virtual std::expected<size_t, Error> write(std::span<const std::byte>) = 0;
    virtual std::expected<void, Error> flush() = 0;
    virtual std::expected<void, Error> replace() = 0;
    virtual void cleanup() noexcept = 0;
};
std::expected<void, Error> write(std::span<const std::byte>, FileIo &);
std::expected<std::vector<std::byte>, Error>
read(const std::filesystem::path &, size_t limit = 512 * 1024 * 1024);
// Caller supplies an existing directory owned by the current token, whose DACL
// grants access only to that user. Reparse directories and destinations fail
// closed.
enum class SaveStep { allocate_path, open, write, flush, replace };
// An internal failure probe observes the temporary path at each save boundary.
// Returning true injects an I/O failure. The path is borrowed for the call.
using SaveProbe = bool (*)(SaveStep, const std::filesystem::path &, void *);
std::expected<void, Error> write(const std::filesystem::path &,
                                 std::span<const std::byte>,
                                 SaveProbe = nullptr, void *context = nullptr);
} // namespace ffssw::cache
