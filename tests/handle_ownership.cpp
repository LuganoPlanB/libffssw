#include "cache/file.h"
#include "windows/resources.h"
#include <cstdlib>
#include <iostream>
#include <new>

namespace {
thread_local int allocations_before_failure = -1;
}

void *operator new(size_t size) {
    if (size == sizeof(HANDLE) && allocations_before_failure >= 0 &&
        allocations_before_failure-- == 0)
        throw std::bad_alloc{};
    if (auto *memory = std::malloc(size ? size : 1))
        return memory;
    throw std::bad_alloc{};
}
void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, size_t) noexcept { std::free(memory); }

namespace {
using ffssw::windows::own_file;
using ffssw::windows::own_search;

int owners() {
    if (own_file(INVALID_HANDLE_VALUE) || own_file(nullptr) ||
        own_search(INVALID_HANDLE_VALUE) || own_search(nullptr))
        return 10;

    struct CountClose {
        int &closed;
        void operator()(void *) const noexcept { ++closed; }
    };
    using CountedHandle = std::unique_ptr<void, CountClose>;
    int closed = 0;
    int first{}, second{};
    try {
        CountedHandle original{&first, CountClose{closed}};
        CountedHandle moved{std::move(original)};
        if (original || moved.get() != &first || closed != 0)
            return 11;
        auto raw = moved.release();
        if (raw != &first || moved || closed != 0)
            return 12;
        moved.reset(raw);
        moved.reset(&second);
        throw std::bad_alloc{};
    } catch (const std::bad_alloc &) {
        if (closed != 2)
            return 13;
    }

    // The raw value returned by get() can be used after borrowing it.
    auto event = own_file(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event)
        return 14;
    const auto signal = [](HANDLE borrowed) { return SetEvent(borrowed); };
    const auto borrowed = event.get();
    if (!signal(borrowed) || WaitForSingleObject(borrowed, 0) != WAIT_OBJECT_0)
        return 15;
    return 0;
}

int allocation_unwind() {
    const auto path = std::filesystem::current_path() / L"ownership-unused-checkpoint";
    // Let Windows initialize the security APIs before taking handle counts.
    (void)ffssw::cache::read(path);
    bool allocation_failed = false;
    for (int attempt = 0; attempt < 16; ++attempt) {
        DWORD before{}, after{};
        if (!GetProcessHandleCount(GetCurrentProcess(), &before))
            return 1;
        try {
            allocations_before_failure = attempt;
            (void)ffssw::cache::read(path);
        } catch (const std::bad_alloc &) {
            allocation_failed = true;
        }
        allocations_before_failure = -1;
        if (!GetProcessHandleCount(GetCurrentProcess(), &after))
            return 2;
        if (before != after) {
            std::cerr << "checkpoint allocation " << attempt
                      << " changed the process handle count from " << before
                      << " to " << after << '\n';
            return 3;
        }
    }
    return allocation_failed ? 0 : 4;
}
}

int main() {
    if (int result = owners()) {
        std::cerr << "scoped ownership failure " << result << '\n';
        return result;
    }
    return allocation_unwind();
}
