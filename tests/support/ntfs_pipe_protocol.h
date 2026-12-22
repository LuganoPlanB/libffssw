#pragma once
#include <cstdint>
namespace winsearch::test_pipe {
inline constexpr wchar_t pipe_name[] = L"\\\\.\\pipe\\libwinsearch-disposable-D-v1";
inline constexpr uint32_t magic = 0x3153574c;
inline constexpr uint32_t capacity = 65536;
enum class Operation : uint32_t { volume = 1, journal = 2, enumerate = 3, read = 4, stop = 5 };
struct Request {
    uint32_t tag{magic}, version{1};
    Operation operation{};
    uint32_t reserved{};
    uint64_t cursor{}, journal_id{};
};
struct Response {
    uint32_t tag{magic}, version{1}, error{}, size{};
};
static_assert(sizeof(Request) == 32 && sizeof(Response) == 16);
inline bool valid(const Request &r) {
    if (r.tag != magic || r.version != 1 || r.reserved)
        return false;
    switch (r.operation) {
    case Operation::volume:
    case Operation::journal:
    case Operation::stop:
        return r.cursor == 0 && r.journal_id == 0;
    case Operation::enumerate:
        return r.journal_id == 0;
    case Operation::read:
        return r.cursor <= INT64_MAX && r.journal_id != 0;
    default:
        return false;
    }
}
} // namespace winsearch::test_pipe
