#include "support/ingestion_fixture.h"
#include "windows/name_policy.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <new>

namespace {
std::size_t active_allocations{};
std::size_t allocations_until_failure{};
bool allocation_failed{};

void* allocate(std::size_t bytes) {
    if (allocations_until_failure && --allocations_until_failure == 0) {
        allocation_failed = true;
        throw std::bad_alloc{};
    }
    auto* value = std::malloc(bytes ? bytes : 1);
    if (!value)
        throw std::bad_alloc{};
    ++active_allocations;
    return value;
}

void release(void* value) noexcept {
    if (value) {
        --active_allocations;
        std::free(value);
    }
}
}

void* operator new(std::size_t bytes) { return allocate(bytes); }
void* operator new[](std::size_t bytes) { return allocate(bytes); }
void operator delete(void* value) noexcept { release(value); }
void operator delete[](void* value) noexcept { release(value); }
void operator delete(void* value, std::size_t) noexcept { release(value); }
void operator delete[](void* value, std::size_t) noexcept { release(value); }

namespace {
using namespace ffssw;
using ffssw::test::IngestionFixture;
constexpr auto entries = 2 * IngestionFixture::group_entries;

#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "line " << __LINE__ << ": " #condition "\n"; return 1; } } while (false)

struct Cancellation {
    std::size_t probes_remaining{};
    bool fired{};
    static int probe(void* context) {
        auto& self = *static_cast<Cancellation*>(context);
        if (!self.probes_remaining || --self.probes_remaining)
            return 0;
        self.fired = true;
        return 1;
    }
};

std::expected<ntfs::VolumeSnapshot, ntfs::Error> scan(
    IngestionFixture& fixture, Cancellation* cancel = nullptr) {
    return ntfs::reconcile(std::wstring(IngestionFixture::root), fixture.inventory(),
                           fixture, cancel ? Cancellation::probe : nullptr, cancel);
}

struct AcrossBatches final : ntfs::DirectoryIo {
    static constexpr std::array<std::size_t, 4> directory_slots{0, 255, 256, 512};

    static std::u16string name(std::size_t slot) {
        auto digits = std::to_wstring(slot);
        return u"entry-" + std::u16string(digits.begin(), digits.end());
    }
    static bool directory(std::size_t slot) {
        return std::ranges::find(directory_slots, slot) != directory_slots.end();
    }
    ntfs::Inventory inventory() {
        ntfs::Inventory result{42, {7}, {}};
        for (std::size_t slot = 0; slot < 515; ++slot)
            result.records.push_back({2 + slot, 1, {}, 0, name(slot)});
        for (auto slot : directory_slots)
            result.records.push_back({1000 + slot, 2 + slot, {}, 0, u"child"});
        return result;
    }
    std::expected<ObjectKey, ntfs::Error> identity(const std::wstring&) override {
        return ObjectKey{42, 1};
    }
    std::expected<ntfs::DirectoryPage, ntfs::Error> list(const std::wstring& path,
        ntfs::CancellationProbe, void*) override {
        ntfs::DirectoryPage page;
        if (path == L"root") {
            for (std::size_t slot = 0; slot < 515; ++slot)
                page.entries.push_back({name(slot), {42, 2 + slot},
                                       directory(slot) ? EntryKind::directory : EntryKind::file});
        } else {
            const auto digits = path.substr(std::wstring_view(L"root\\entry-").size());
            const auto slot = std::stoul(digits);
            page.entries.push_back({u"child", {42, 1000 + slot}, EntryKind::file});
        }
        return page;
    }
};
}

int main() {
    IngestionFixture fixture(entries);
    const auto initial = scan(fixture);
    CHECK(initial && initial->skipped == 0);
    CHECK(initial->snapshot->searchable_entries().size() == entries);

    // Arm after the root page was added and the first large child page returned.
    // The test observes the request inside the adapter, after there is work to discard.
    fixture.lists = 0;
    Cancellation cancellation;
    fixture.context = &cancellation;
    fixture.after_list = [](IngestionFixture& source) {
        if (source.lists == 2)
            static_cast<Cancellation*>(source.context)->probes_remaining = 650;
    };
    const auto before_cancel = active_allocations;
    {
        const auto cancelled = scan(fixture, &cancellation);
        CHECK(cancellation.fired);
        CHECK(!cancelled && cancelled.error().code == ntfs::Code::cancelled);
        CHECK(fixture.lists == 2);
    }
    CHECK(active_allocations == before_cancel);

    fixture.lists = 0;
    fixture.after_list = [](IngestionFixture& source) {
        if (source.lists == 2)
            allocations_until_failure = 1024;
    };
    const auto before_failure = active_allocations;
    bool caught = false;
    try {
        (void)scan(fixture);
    } catch (const std::bad_alloc&) {
        caught = true;
    }
    CHECK(caught && allocation_failed && allocations_until_failure == 0 && fixture.lists == 2);
    CHECK(active_allocations == before_failure);

    fixture.lists = 0;
    fixture.after_list = nullptr;
    {
        const auto retry = scan(fixture);
        CHECK(retry && retry->skipped == 0 && fixture.lists == 3);
        CHECK(retry->snapshot->searchable_entries().size() == entries);
        CHECK(std::ranges::equal(initial->snapshot->ordered_ids(), retry->snapshot->ordered_ids()));
        for (auto id : retry->snapshot->ordered_ids()) {
            const auto& expected = initial->snapshot->entries()[id];
            const auto& row = retry->snapshot->entries()[id];
            CHECK(row.identity == expected.identity && row.parent == expected.parent &&
                  row.kind == expected.kind && retry->snapshot->name(id) == initial->snapshot->name(id));
        }
    }
    CHECK(active_allocations == before_failure);

    AcrossBatches boundaries;
    const auto mixed = ntfs::reconcile(L"root", boundaries.inventory(), boundaries);
    CHECK(mixed && mixed->skipped == 0 && mixed->snapshot->searchable_entries().size() == 519);
    for (auto id : mixed->snapshot->ordered_ids()) {
        const auto& entry = mixed->snapshot->entries()[id];
        if (entry.identity.low < 1000)
            continue;
        const auto slot = entry.identity.low - 1000;
        CHECK(entry.parent == slot + 1);
        CHECK(mixed->snapshot->name(entry.parent) == AcrossBatches::name(slot));
        CHECK(mixed->snapshot->name(id) == u"child");
    }
    std::cout << "ingestion interruption, allocation cleanup and batch retry passed\n";
}
