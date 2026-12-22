#ifndef LIBWINSEARCH_H
#define LIBWINSEARCH_H

#include <stdint.h>
#include <stddef.h>

#if defined(WINSEARCH_STATIC)
#define WINSEARCH_API
#elif defined(WINSEARCH_BUILDING_DLL)
#define WINSEARCH_API __declspec(dllexport)
#else
#define WINSEARCH_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef int32_t winsearch_status;
#define WINSEARCH_OK ((winsearch_status)0)
#define WINSEARCH_INVALID_ARGUMENT ((winsearch_status)1)
#define WINSEARCH_OUT_OF_MEMORY ((winsearch_status)2)
#define WINSEARCH_INTERNAL_ERROR ((winsearch_status)3)
#define WINSEARCH_BUFFER_TOO_SMALL ((winsearch_status)4)
#define WINSEARCH_CANCELLED ((winsearch_status)5)
#define WINSEARCH_IO_ERROR ((winsearch_status)6)
#define WINSEARCH_PARTIAL ((winsearch_status)7)
#define WINSEARCH_UNSUPPORTED ((winsearch_status)8)
#define WINSEARCH_ACCESS_DENIED ((winsearch_status)9)
#define WINSEARCH_STALE ((winsearch_status)10)
#define WINSEARCH_REBUILD_REQUIRED ((winsearch_status)11)
#define WINSEARCH_SHUTDOWN ((winsearch_status)12)

#define WINSEARCH_ABI_VERSION UINT32_C(1)

/* Write ABI version 1 to caller-owned storage. NULL returns INVALID_ARGUMENT.
 * No allocation or ownership transfer occurs. Exceptions never cross this ABI;
 * allocation failures map to OUT_OF_MEMORY, other exceptions to INTERNAL_ERROR.
 *
 * Handles are opaque and released only
 * through their matching library function. Caller buffers remain caller-owned;
 * the DLL never frees them. UTF-16 lengths count 16-bit code units explicitly,
 * rather than bytes or Unicode characters.
 */
WINSEARCH_API winsearch_status winsearch_get_abi_version(uint32_t *out);

typedef struct winsearch_index winsearch_index;
typedef struct winsearch_query winsearch_query;
typedef uint32_t winsearch_entry_id;
typedef int (*winsearch_scan_cancel)(void *context);
/* Explicit trusted local volume provider. drive is one ASCII drive letter.
 * Requires caller volume access and an existing USN journal; never elevates.
 * Volume metadata can reveal names beyond normal directory visibility. Do not
 * share an index with other users. Directory evidence reconciles hard links;
 * denied/unresolved/reparse subtrees produce PARTIAL with a usable index.
 * Captured cursor precedes ingestion: results are not a live/fresh generation.
 * OK/PARTIAL own *out; failures leave it NULL. No journal settings are changed.
 */
typedef struct winsearch_volume_cursor {
    uint64_t volume_serial;
    uint64_t journal_id;
    int64_t next_usn;
} winsearch_volume_cursor;
WINSEARCH_API winsearch_status winsearch_open_volume(uint16_t drive,
    winsearch_scan_cancel cancel, void *context, winsearch_index **out,
    uint64_t *skipped, winsearch_volume_cursor *cursor);
/* A generation publishes snapshot, cursor and metadata coverage together.
 * Fresh means caught up to a captured journal end, not continuous monitoring.
 * skipped independently reports incomplete metadata. Folder indexes are STATIC.
 * Refresh/rebuild serialize writers; existing queries retain their generation.
 * Failures preserve snapshot/cursor and mark stale or rebuild-required.
 * Rebuild explicitly replaces lost journal history with a fresh inventory.
 * Shutdown prevents publication, waits for an active writer and keeps queries
 * usable. Join callers before index_release; callbacks must not reenter updates.
 */
#define WINSEARCH_GENERATION_STATIC UINT32_C(0)
#define WINSEARCH_GENERATION_FRESH UINT32_C(1)
#define WINSEARCH_GENERATION_STALE UINT32_C(2)
#define WINSEARCH_GENERATION_REBUILD_REQUIRED UINT32_C(3)
#define WINSEARCH_GENERATION_SHUTDOWN UINT32_C(4)
typedef struct winsearch_generation {
    winsearch_volume_cursor cursor;
    uint64_t skipped;
    uint64_t generation;
    uint32_t state;
} winsearch_generation;
WINSEARCH_API winsearch_status winsearch_refresh(winsearch_index *, winsearch_scan_cancel, void *);
WINSEARCH_API winsearch_status winsearch_rebuild(winsearch_index *, winsearch_scan_cancel, void *);
WINSEARCH_API winsearch_status winsearch_get_generation(const winsearch_index *, winsearch_generation *);
WINSEARCH_API winsearch_status winsearch_shutdown(winsearch_index *);
/* Explicit persistence for trusted local volume indexes. checkpoint requires a
 * FRESH generation and snapshots its cursor/coverage together. Caller supplies
 * a private existing directory owned by the current process user, with only
 * that user in its DACL. All ancestors and the file must be non-reparse local
 * paths. Paths have explicit UTF-16 lengths, excluding NUL; embedded NUL fails.
 * Restore validates within a combined 512 MiB input and conservative working-storage budget
 * checkpoint, live volume/journal and catches up before publishing FRESH.
 * Missing/corrupt/incompatible/stale checkpoints cause a fresh inventory; rebuilt
 * reports this fallback. Unsafe permissions fail with ACCESS_DENIED. No implicit
 * save occurs. Oversized saves return INVALID_ARGUMENT before replacing bytes.
 * Checksum detects corruption, not malicious authenticated input.
 * OK/PARTIAL return *out; failures leave it NULL. Existing reader lifetime rules
 * apply. Same-user concurrent cache path mutation is outside this trust boundary.
 */
WINSEARCH_API winsearch_status winsearch_checkpoint(const winsearch_index *, const uint16_t *path, size_t path_units);
WINSEARCH_API winsearch_status winsearch_restore_volume(uint16_t drive, const uint16_t *path, size_t path_units,
    winsearch_scan_cancel, void *context, winsearch_index **out, uint32_t *rebuilt);
/* Synchronous scan under caller credentials. Absolute local drive paths only.
 * Reparse roots are rejected; reparse descendants are listed but never followed.
 * skipped counts omitted subtrees/entries or interrupted directory listings.
 * OK and PARTIAL return an owned index; all other statuses return NULL.
 * PARTIAL means names may be missing. Live traversal is not a security sandbox:
 * concurrent renames/replacements can change the tree while it is being read.
 * Optional cancel callback runs on this thread; nonzero cancels with no index.
 * root_units excludes NUL; embedded NUL and lengths >= 32767 are invalid.
 */
WINSEARCH_API winsearch_status winsearch_open_folder(const uint16_t *root,
    size_t root_units, winsearch_scan_cancel cancel, void *context,
    winsearch_index **out, uint64_t *skipped);
#define WINSEARCH_MATCH_EXACT UINT32_C(0)
#define WINSEARCH_MATCH_IGNORE_CASE UINT32_C(1)

/* Literal basename substring, no normalization; empty matches all names.
 * IGNORE_CASE uses Windows ordinal comparison on fixed UTF-16 windows.
 * Results use raw unsigned UTF-16 basename order, then entry ID. IDs belong
 * only to the pinned snapshot. The synthetic root is excluded from hits.
 * Create copies term (NULL permitted only with zero units) and pins the index;
 * releasing index first is supported. On failure *out is NULL when provided.
 */
WINSEARCH_API winsearch_status winsearch_query_create(const winsearch_index *index,
    const uint16_t *term, size_t term_units, uint32_t mode, winsearch_query **out);
/* Caller supplies positive capacity. Successful exhaustion writes zero IDs.
 * CANCELLED sets written to zero; ignore buffer contents on any error.
 * Queries have one reader: next/path_copy calls must not overlap. Only cancel
 * may race a reader. Cancellation is permanent and cooperative. Join all
 * callers before release. Distinct queries may read the same index concurrently.
 */
WINSEARCH_API winsearch_status winsearch_query_next(winsearch_query *query,
    winsearch_entry_id *ids, size_t capacity, size_t *written);
WINSEARCH_API void winsearch_query_cancel(winsearch_query *query);
/* Copy a relative path with backslash separators, including trailing NUL.
 * required includes NUL. NULL buffer with zero capacity measures the path and
 * returns BUFFER_TOO_SMALL. Short buffers are untouched. Root ID zero yields
 * an empty path. A caller must use IDs from this query's snapshot.
 */
WINSEARCH_API winsearch_status winsearch_path_copy(const winsearch_query *query,
    winsearch_entry_id id, uint16_t *buffer, size_t capacity, size_t *required);
/* NULL releases/cancellation are harmless. Other pointers must be live handles
 * returned by this library. Double release and concurrent release are invalid.
 */
WINSEARCH_API void winsearch_query_release(winsearch_query *query);
WINSEARCH_API void winsearch_index_release(winsearch_index *index);

#ifdef __cplusplus
}
#endif

#endif
