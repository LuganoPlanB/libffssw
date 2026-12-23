/** @file libffssw.hpp
 * @brief Optional C++23 client interface for the libffssw C DLL.
 */
#ifndef LIBFFSSW_HPP
#define LIBFFSSW_HPP

#include "libffssw.h"

#include <expected>
#include <memory>
#include <new>
#include <span>
#include <stop_token>
#include <vector>

namespace ffssw {

/** Construct a borrowed Linux root. @param fd Directory descriptor. @return Tagged root. */
[[nodiscard]] inline ffssw_root directory_fd(int32_t fd) noexcept {
    return ffssw_root_directory_fd(fd);
}
/** Construct a Windows root. @param letter ASCII drive letter. @return Tagged root. */
[[nodiscard]] inline ffssw_root drive_letter(int32_t letter) noexcept {
    return ffssw_root_drive_letter(letter);
}

/** Successful publication and its coverage, corresponding to the C status. */
enum class coverage : ffssw_status {
    complete = FFSSW_OK,
    partial = FFSSW_PARTIAL,
};

namespace detail {

struct index_release {
    void operator()(ffssw_index *handle) const noexcept { ffssw_index_release(handle); }
};

struct query_release {
    void operator()(ffssw_query *handle) const noexcept { ffssw_query_release(handle); }
};

inline int poll_stop(void *context) noexcept {
    return static_cast<const std::stop_token *>(context)->stop_requested();
}

inline std::expected<coverage, ffssw_status> publication(ffssw_status status) noexcept {
    if (status == FFSSW_OK || status == FFSSW_PARTIAL)
        return static_cast<coverage>(status);
    return std::unexpected(status);
}

} // namespace detail

/** Owns a stop source for synchronous scans and updates.
 *
 * Keep a token in the worker and call request_stop() on the controller.
 * A token stays valid after moving or destroying its source. Use a new update
 * for a new cancellation cycle. The C DLL polls the token during the call.
 */
class update {
public:
    /** Allocate the stop state. Allocation failure returns FFSSW_OUT_OF_MEMORY. */
    static std::expected<update, ffssw_status> create() noexcept {
        try {
            return update{};
        } catch (const std::bad_alloc &) {
            return std::unexpected(FFSSW_OUT_OF_MEMORY);
        }
    }

    update(update &&) noexcept = default;
    update &operator=(update &&) noexcept = default;

    [[nodiscard]] std::stop_token token() const noexcept { return stop_.get_token(); }
    bool request_stop() noexcept { return stop_.request_stop(); }

private:
    update() = default;
    std::stop_source stop_;
};

/** One search cursor owning its pinned snapshot independently of the index.
 *
 * Make one page, path or name read at a time. Cancel may run concurrently
 * with a read and is permanent. Wait for all calls to finish before moving
 * or destroying the owner.
 */
class query {
public:
    query(query &&) noexcept = default;
    query &operator=(query &&) noexcept = default;

    /** Read into nonempty caller storage. An empty successful page means end.
     *
     * The view borrows the storage. Consume it before overwriting or releasing
     * the storage. Discard its contents if the read returns an error.
     */
    [[nodiscard]] std::expected<std::span<const ffssw_entry_id>, ffssw_status>
    next_page(std::span<ffssw_entry_id> storage) noexcept {
        size_t written{};
        const auto status = ffssw_query_next(handle_.get(), storage.data(), storage.size(), &written);
        if (status != FFSSW_OK)
            return std::unexpected(status);
        return storage.first(written);
    }

    /** Read a relative path into reusable storage. The view excludes the NUL.
     *
     * The view borrows the vector. Consume it before modifying or destroying
     * the vector, including reuse in another path or name call.
     */
    [[nodiscard]] std::expected<std::span<const uint16_t>, ffssw_status>
    path(ffssw_entry_id id, std::vector<uint16_t> &storage) const noexcept {
        return copy_text(ffssw_path_copy, id, storage);
    }

    /** Read a basename using the same storage and view rules as path(). */
    [[nodiscard]] std::expected<std::span<const uint16_t>, ffssw_status>
    name(ffssw_entry_id id, std::vector<uint16_t> &storage) const noexcept {
        return copy_text(ffssw_name_copy, id, storage);
    }

    void cancel() const noexcept { ffssw_query_cancel(handle_.get()); }

private:
    friend class index;
    explicit query(ffssw_query *handle) noexcept : handle_(handle) {}

    std::expected<std::span<const uint16_t>, ffssw_status> copy_text(
        decltype(&ffssw_path_copy) copy, ffssw_entry_id id,
        std::vector<uint16_t> &storage) const noexcept {
        size_t required{};
        auto status = copy(handle_.get(), id, storage.data(), storage.size(), &required);
        if (status == FFSSW_BUFFER_TOO_SMALL) {
            if (required > storage.max_size())
                return std::unexpected(FFSSW_OUT_OF_MEMORY);
            try {
                storage.resize(required);
            } catch (const std::bad_alloc &) {
                return std::unexpected(FFSSW_OUT_OF_MEMORY);
            }
            status = copy(handle_.get(), id, storage.data(), storage.size(), &required);
        }
        if (status != FFSSW_OK)
            return std::unexpected(status);
        return std::span<const uint16_t>(storage).first(required - 1);
    }

    std::unique_ptr<ffssw_query, detail::query_release> handle_;
};

/** The C status and metadata captured when an index was opened. */
struct open_info {
    ffssw_status status;
    uint64_t skipped;
    ffssw_volume_cursor cursor;
};

/** One static folder, live Linux tree or Windows NTFS index.
 *
 * Scans and updates are synchronous. For a live index, call shutdown() to
 * stop publication and wait for its current writer. Let all calls finish
 * before moving, replacing or destroying the owner. Existing queries remain
 * usable after refresh, shutdown or index destruction.
 *
 * Pass UTF-16 as spans of uint16_t code units, excluding the terminator.
 * Moved-from owners may be destroyed or assigned a new owner.
 */
class index {
public:
    index(index &&) noexcept = default;
    index &operator=(index &&) noexcept = default;

    /** A partial scan returns an index with FFSSW_PARTIAL in opening(). */
    [[nodiscard]] static std::expected<index, ffssw_status> open_folder(
        std::span<const uint16_t> root, std::stop_token stop = {}) noexcept {
        ffssw_index *raw{};
        open_info info{};
        info.status = ffssw_open_folder(root.data(), root.size(),
            stop.stop_possible() ? detail::poll_stop : nullptr, &stop, &raw, &info.skipped);
        return opened(raw, info);
    }

    /** Open a live root and retain its opening cursor and coverage. */
    [[nodiscard]] static std::expected<index, ffssw_status> open_volume(
        ffssw_root root, std::stop_token stop = {}) noexcept {
        ffssw_index *raw{};
        open_info info{};
        info.status = ffssw_open_volume(root, stop.stop_possible() ? detail::poll_stop : nullptr,
            &stop, &raw, &info.skipped, &info.cursor);
        return opened(raw, info);
    }

    [[nodiscard]] open_info opening() const noexcept { return opening_; }

    [[nodiscard]] std::expected<query, ffssw_status> search(
        std::span<const uint16_t> term = {}, uint32_t mode = FFSSW_MATCH_EXACT) const noexcept {
        ffssw_query *raw{};
        const auto status = ffssw_query_create(handle_.get(), term.data(), term.size(), mode, &raw);
        if (status != FFSSW_OK)
            return std::unexpected(status);
        return query(raw);
    }

    [[nodiscard]] std::expected<query, ffssw_status> search(
        const ffssw_query_options &options) const noexcept {
        ffssw_query *raw{};
        const auto status = ffssw_query_create_ex(handle_.get(), &options, &raw);
        if (status != FFSSW_OK)
            return std::unexpected(status);
        return query(raw);
    }

    [[nodiscard]] std::expected<coverage, ffssw_status> refresh(std::stop_token stop = {}) const noexcept {
        return detail::publication(ffssw_refresh(handle_.get(),
            stop.stop_possible() ? detail::poll_stop : nullptr, &stop));
    }

    [[nodiscard]] std::expected<coverage, ffssw_status> rebuild(std::stop_token stop = {}) const noexcept {
        return detail::publication(ffssw_rebuild(handle_.get(),
            stop.stop_possible() ? detail::poll_stop : nullptr, &stop));
    }

    [[nodiscard]] std::expected<ffssw_generation, ffssw_status> generation() const noexcept {
        ffssw_generation value{};
        const auto status = ffssw_get_generation(handle_.get(), &value);
        if (status != FFSSW_OK)
            return std::unexpected(status);
        return value;
    }

    [[nodiscard]] std::expected<void, ffssw_status> shutdown() const noexcept {
        const auto status = ffssw_shutdown(handle_.get());
        if (status != FFSSW_OK)
            return std::unexpected(status);
        return {};
    }

private:
    index(ffssw_index *handle, open_info info) noexcept : handle_(handle), opening_(info) {}

    static std::expected<index, ffssw_status> opened(ffssw_index *handle, open_info info) noexcept {
        if (info.status != FFSSW_OK && info.status != FFSSW_PARTIAL)
            return std::unexpected(info.status);
        return index(handle, info);
    }

    std::unique_ptr<ffssw_index, detail::index_release> handle_;
    open_info opening_;
};

} // namespace ffssw

#endif
