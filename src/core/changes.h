#pragma once

#include "source.h"

namespace ffssw {
struct ChangeSet {
    std::vector<ffssw_change> hints;
    bool limited{};
};

std::expected<ChangeSet, ffssw_status> compare_inventories(
    const Snapshot &before, const Snapshot &after, bool stable_identities,
    const SourceChanges::ContentHints &content, ScanCancellation cancel);
}
