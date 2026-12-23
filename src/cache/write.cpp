#include "file.h"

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
} // namespace ffssw::cache
