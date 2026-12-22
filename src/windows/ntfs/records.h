#pragma once
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>
namespace winsearch::ntfs {
enum class Code { malformed, unsupported, access_denied, io, end, no_progress, invalid_argument, cancelled };
struct Error {
    Code code;
    unsigned long native{};
};
// An MFT continuation is not a USN journal position.
struct FileReferenceCursor {
    uint64_t value{};
};
struct JournalUsn {
    int64_t value{};
};
struct Record {
    uint64_t file{}, parent{};
    JournalUsn usn;
    uint32_t attributes{};
    std::u16string name;
    uint32_t reason{};
};
struct EnumerationPage {
    FileReferenceCursor next;
    std::vector<Record> records;
};
// Supports USN_RECORD_V2 only; unknown versions fail the entire page.
std::expected<EnumerationPage, Error> parse_enumeration(std::span<const std::byte>);
} // namespace winsearch::ntfs
