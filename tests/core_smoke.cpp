#include "core/handles.h"

#include <array>
#include <iostream>

using namespace ffssw;

#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "line " << __LINE__ << ": " #condition "\n"; return 1; } } while (false)

namespace {
struct CancelSecond {
    int calls{};
    static int probe(void* context) {
        return ++static_cast<CancelSecond*>(context)->calls == 2;
    }
};

struct MemorySource final : Source {
    SourceCapabilities capabilities() const noexcept override { return {}; }
    std::expected<SourceSnapshot, ffssw_status> scan(ScanCancellation cancel) override {
        auto snapshot = build_catalogue([](CatalogBuilder& builder)
            -> std::expected<void, ffssw_status> {
            const std::array batch{BatchEntry{{1, 7, 0}, u"replacement", EntryKind::file}};
            if (!builder.append(root_id, batch, {}))
                return std::unexpected(FFSSW_INTERNAL_ERROR);
            return {};
        }, cancel, [](CatalogError error) {
            return error == CatalogError::cancelled ? FFSSW_CANCELLED : FFSSW_INTERNAL_ERROR;
        });
        if (!snapshot)
            return std::unexpected(snapshot.error());
        return SourceSnapshot{std::move(*snapshot), 0, {}};
    }
};
}

int main() {
    CatalogBuilder builder;
    const auto directory = builder.add(root_id, {1, 1, 0}, u"tree", EntryKind::directory);
    CHECK(directory && *directory == 1);
    const std::array batch{
        BatchEntry{{1, 2, 0}, u"zeta", EntryKind::file},
        BatchEntry{{1, 3, 0}, u"alpha", EntryKind::file}};
    CancelSecond cancel;
    const auto cancelled = builder.append(*directory, batch, {CancelSecond::probe, &cancel});
    CHECK(!cancelled && cancelled.error() == CatalogError::cancelled);
    CHECK(cancel.calls == 2); // One entry was appended before rollback.
    const auto first = builder.append(*directory, batch, {});
    CHECK(first && *first == 2); // Cancelled entries did not consume IDs.
    auto frozen = std::move(builder).freeze();
    CHECK(frozen && frozen->entries().size() == 4);
    CHECK(frozen->name(2) == u"zeta" && frozen->name(3) == u"alpha");
    CHECK((std::vector<EntryId>{frozen->ordered_ids().begin(), frozen->ordered_ids().end()}
        == std::vector<EntryId>{3, 1, 2}));
    CHECK(frozen->key(2).parent == 1);
    auto pinned = std::make_shared<const Snapshot>(std::move(*frozen));

    CatalogBuilder invalid;
    CHECK(invalid.add(99, {1, 4, 0}, u"orphan", EntryKind::file));
    const auto rejected = std::move(invalid).freeze();
    CHECK(!rejected && rejected.error() == CatalogError::invalid_parent);

    ffssw_index index{pinned};
    index.source = std::make_unique<MemorySource>();
    CHECK(index.refresh(true, nullptr, nullptr) == FFSSW_OK);
    CHECK(index.generation.generation == 1 && index.generation.state == FFSSW_GENERATION_STATIC);
    CHECK(index.snapshot->name(1) == u"replacement");
    CHECK(pinned->name(2) == u"zeta" && pinned->entries().size() == 4);
    CHECK(index.shutdown() == FFSSW_OK);
    CHECK(index.refresh(true, nullptr, nullptr) == FFSSW_SHUTDOWN);
}
