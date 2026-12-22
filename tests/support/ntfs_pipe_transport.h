#pragma once
#include <cstdint>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace winsearch::test_pipe {
struct Handle {
    HANDLE value{INVALID_HANDLE_VALUE};
    ~Handle() {
        if (value != INVALID_HANDLE_VALUE && value)
            CloseHandle(value);
    }
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
};
inline bool finish(HANDLE pipe, OVERLAPPED &operation, BOOL immediate, DWORD &count) {
    if (immediate)
        return true;
    if (GetLastError() != ERROR_IO_PENDING)
        return false;
    if (WaitForSingleObject(operation.hEvent, 5000) != WAIT_OBJECT_0) {
        CancelIoEx(pipe, &operation);
        WaitForSingleObject(operation.hEvent, INFINITE);
        return false;
    }
    return GetOverlappedResult(pipe, &operation, &count, FALSE) != FALSE;
}
inline bool transfer(HANDLE pipe, void *data, DWORD size, bool write) {
    Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!event.value)
        return false;
    OVERLAPPED operation{};
    operation.hEvent = event.value;
    DWORD count{};
    BOOL result = write ? WriteFile(pipe, data, size, &count, &operation)
                        : ReadFile(pipe, data, size, &count, &operation);
    return finish(pipe, operation, result, count) && count == size;
}
inline bool acknowledge(HANDLE pipe) {
    uint32_t ack{};
    return transfer(pipe, &ack, sizeof(ack), false) && ack == 0x3153574c;
}
} // namespace winsearch::test_pipe
