#include "records.h"
#include <cstring>
namespace ffssw::ntfs {
template <class T> static T read(std::span<const std::byte> b, size_t p) {
    T value;
    std::memcpy(&value, b.data() + p, sizeof(value));
    return value;
}
std::expected<EnumerationPage, Error> parse_enumeration(std::span<const std::byte> b,
                                                       CancellationProbe cancel, void *context) {
    if (b.size() < 8 || b.size() > record_page_limit)
        return std::unexpected(Error{Code::malformed});
    EnumerationPage page{{read<uint64_t>(b, 0)}, {}};
    size_t cursor = 8;
    while (cursor < b.size()) {
        constexpr size_t records_per_poll = 64;
        if (cancel && page.records.size() % records_per_poll == 0 && cancel(context))
            return std::unexpected(Error{Code::cancelled});
        auto r = b.subspan(cursor);
        if (r.size() < 8)
            return std::unexpected(Error{Code::malformed});
        const auto size = read<uint32_t>(r, 0);
        if (size < 8 || size > r.size() || size % 8)
            return std::unexpected(Error{Code::malformed});
        if (read<uint16_t>(r, 4) != 2 || read<uint16_t>(r, 6) != 0)
            return std::unexpected(Error{Code::unsupported});
        if (size < 60)
            return std::unexpected(Error{Code::malformed});
        const auto length = read<uint16_t>(r, 56), offset = read<uint16_t>(r, 58);
        if (length % 2 || offset % 2 || offset < 60 || offset > size || length > size - offset)
            return std::unexpected(Error{Code::malformed});
        Record record{read<uint64_t>(r, 8),
                      read<uint64_t>(r, 16),
                      {read<int64_t>(r, 24)},
                      read<uint32_t>(r, 52),
                      {}};
        record.name.resize(length / 2);
        if (length)
            std::memcpy(record.name.data(), r.data() + offset, length);
        record.reason = read<uint32_t>(r, 40);
        page.records.push_back(std::move(record));
        cursor += size;
    }
    return page;
}
} // namespace ffssw::ntfs
