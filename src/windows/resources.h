#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <memory>

namespace ffssw::windows {
struct CloseFile {
    void operator()(HANDLE value) const noexcept { CloseHandle(value); }
};
struct CloseSearch {
    void operator()(HANDLE value) const noexcept { FindClose(value); }
};
struct FreeLocal {
    void operator()(void *value) const noexcept { LocalFree(value); }
};

using FileHandle = std::unique_ptr<void, CloseFile>;
using FindHandle = std::unique_ptr<void, CloseSearch>;
using LocalAllocation = std::unique_ptr<void, FreeLocal>;

inline HANDLE nullable_handle(HANDLE value) noexcept {
    return value == INVALID_HANDLE_VALUE ? nullptr : value;
}
inline FileHandle own_file(HANDLE value) noexcept {
    return FileHandle{nullable_handle(value)};
}
inline FindHandle own_search(HANDLE value) noexcept {
    return FindHandle{nullable_handle(value)};
}
}
