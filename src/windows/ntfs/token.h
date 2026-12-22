#pragma once
#include "core/source.h"
#include <array>
#include <bit>
#include <optional>

namespace ffssw::ntfs {
struct NtfsSource : Source {};

inline SourceToken encode_token(ffssw_volume_cursor cursor) {
    SourceToken token;
    token.reserve(24);
    for (auto value : {cursor.volume_serial, cursor.journal_id,
                       std::bit_cast<uint64_t>(cursor.next_usn)}) {
        for (unsigned shift = 0; shift < 64; shift += 8)
            token.push_back(static_cast<std::byte>((value >> shift) & 0xff));
    }
    return token;
}

inline std::optional<ffssw_volume_cursor> decode_token(std::span<const std::byte> token) {
    if (token.size() != 24)
        return std::nullopt;
    std::array<uint64_t, 3> fields{};
    for (size_t field = 0; field < fields.size(); ++field) {
        for (unsigned byte = 0; byte < 8; ++byte)
            fields[field] |= std::to_integer<uint64_t>(token[field * 8 + byte]) << (8 * byte);
    }
    const auto next = std::bit_cast<int64_t>(fields[2]);
    if (next < 0)
        return std::nullopt;
    return ffssw_volume_cursor{fields[0], fields[1], next};
}
} // namespace ffssw::ntfs
