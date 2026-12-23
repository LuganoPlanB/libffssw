#include "source.h"
#include "codec.h"
#include "core/handles.h"
#include "root.h"
#include <new>
#include <stdexcept>

namespace {
template<class F> ffssw_status boundary(F &&operation) noexcept {
    try { return operation(); }
    catch (const std::length_error &) { return FFSSW_INVALID_ARGUMENT; }
    catch (const std::bad_alloc &) { return FFSSW_OUT_OF_MEMORY; }
    catch (...) { return FFSSW_INTERNAL_ERROR; }
}
std::expected<std::string, ffssw_status> path(const uint16_t *input, size_t units) {
    if (!input || !units || units > std::u16string{}.max_size())
        return std::unexpected(FFSSW_INVALID_ARGUMENT);
    std::u16string text;
    text.reserve(units);
    for (size_t i = 0; i < units; ++i)
        text.push_back(static_cast<char16_t>(input[i]));
    auto encoded = ffssw::linux_names::encode(text, ffssw::linux_names::NameForm::path);
    if (!encoded) return std::unexpected(FFSSW_INVALID_ARGUMENT);
    return std::move(*encoded);
}
}
extern "C" ffssw_status ffssw_open_folder(const uint16_t *root, size_t units,
    ffssw_scan_cancel cancel, void *context, ffssw_index **out, uint64_t *skipped) {
    if (out) *out = nullptr;
    if (skipped) *skipped = 0;
    if (!out || !skipped) return FFSSW_INVALID_ARGUMENT;
    return boundary([&]() -> ffssw_status {
        auto name = path(root, units);
        if (!name) return name.error();
        ffssw::linux_fs::TreeSource source(std::move(*name));
        auto candidate = source.scan({cancel, context});
        if (!candidate) return candidate.error();
        auto index = std::make_unique<ffssw_index>(std::move(candidate->snapshot));
        index->generation.skipped = candidate->skipped;
        // A folder is a static snapshot: do not retain its scan source.
        if (cancel && cancel(context)) return FFSSW_CANCELLED;
        *skipped = candidate->skipped;
        *out = index.release();
        return *skipped ? FFSSW_PARTIAL : FFSSW_OK;
    });
}
extern "C" ffssw_status ffssw_open_volume(ffssw_root root, ffssw_scan_cancel cancel,
    void *context, ffssw_index **out, uint64_t *skipped, ffssw_volume_cursor *cursor) {
    if (out) *out = nullptr;
    if (skipped) *skipped = 0;
    if (cursor) *cursor = {};
    if (!out || !skipped || !cursor || !ffssw::valid_root(root, FFSSW_ROOT_DIRECTORY_FD))
        return FFSSW_INVALID_ARGUMENT;
    return boundary([&]() -> ffssw_status {
        auto index = ffssw::linux_fs::make_live_index(root.value, {cancel, context});
        if (!index) return index.error();
        *skipped = (*index)->generation.skipped;
        *out = index->release();
        return *skipped ? FFSSW_PARTIAL : FFSSW_OK;
    });
}
extern "C" ffssw_status ffssw_restore_volume(ffssw_root root, const uint16_t *input,
    size_t units, ffssw_scan_cancel, void *, ffssw_index **out, uint32_t *rebuilt) {
    if (out) *out = nullptr;
    if (rebuilt) *rebuilt = 0;
    if (!out || !rebuilt || !ffssw::valid_root(root, FFSSW_ROOT_DIRECTORY_FD))
        return FFSSW_INVALID_ARGUMENT;
    return boundary([&]() -> ffssw_status {
        auto name = path(input, units);
        if (!name || name->front() != '/') return FFSSW_INVALID_ARGUMENT;
        return FFSSW_UNSUPPORTED;
    });
}
extern "C" ffssw_status ffssw_checkpoint(const ffssw_index *index,
    const uint16_t *input, size_t units) {
    if (!index) return FFSSW_INVALID_ARGUMENT;
    return boundary([&]() -> ffssw_status {
        auto name = path(input, units);
        if (!name || name->front() != '/') return FFSSW_INVALID_ARGUMENT;
        return FFSSW_UNSUPPORTED;
    });
}
