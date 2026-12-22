/* libffssw - The Fastest File System Search in the West */
#ifndef LIBFFSSW_H
#define LIBFFSSW_H

#include <stdint.h>
#include <stddef.h>

#if defined(FFSSW_STATIC)
#define FFSSW_API
#elif defined(FFSSW_BUILDING_DLL)
#define FFSSW_API __declspec(dllexport)
#else
#define FFSSW_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef int32_t ffssw_status;
#define FFSSW_OK ((ffssw_status)0)
#define FFSSW_INVALID_ARGUMENT ((ffssw_status)1)
#define FFSSW_OUT_OF_MEMORY ((ffssw_status)2)
#define FFSSW_INTERNAL_ERROR ((ffssw_status)3)
#define FFSSW_BUFFER_TOO_SMALL ((ffssw_status)4)
#define FFSSW_CANCELLED ((ffssw_status)5)
#define FFSSW_IO_ERROR ((ffssw_status)6)
#define FFSSW_PARTIAL ((ffssw_status)7)
#define FFSSW_UNSUPPORTED ((ffssw_status)8)
#define FFSSW_ACCESS_DENIED ((ffssw_status)9)
#define FFSSW_STALE ((ffssw_status)10)
#define FFSSW_REBUILD_REQUIRED ((ffssw_status)11)
#define FFSSW_SHUTDOWN ((ffssw_status)12)

#define FFSSW_ABI_VERSION UINT32_C(1)

/* Write ABI version 1 to caller-owned storage. NULL returns INVALID_ARGUMENT.
 * No allocation or ownership transfer occurs. Exceptions never cross this ABI;
 * allocation failures map to OUT_OF_MEMORY, other exceptions to INTERNAL_ERROR.
 *
 * Handles are opaque and released only
 * through their matching library function. Caller buffers remain caller-owned;
 * the DLL never frees them. UTF-16 lengths count 16-bit code units explicitly,
 * rather than bytes or Unicode characters.
 */
FFSSW_API ffssw_status ffssw_get_abi_version(uint32_t *out);

typedef struct ffssw_index ffssw_index;
typedef struct ffssw_query ffssw_query;
typedef uint32_t ffssw_entry_id;
typedef int (*ffssw_scan_cancel)(void *context);
/* Explicit trusted local volume provider. drive is one ASCII drive letter.
 * Requires caller volume access and an existing USN journal; never elevates.
 * Volume metadata can reveal names beyond normal directory visibility. Do not
 * share an index with other users. Directory evidence reconciles hard links;
 * denied/unresolved/reparse subtrees produce PARTIAL with a usable index.
 * Captured cursor precedes ingestion: results are not a live/fresh generation.
 * OK/PARTIAL own *out; failures leave it NULL. No journal settings are changed.
 */
typedef struct ffssw_volume_cursor {
    uint64_t volume_serial;
    uint64_t journal_id;
    int64_t next_usn;
} ffssw_volume_cursor;
FFSSW_API ffssw_status ffssw_open_volume(uint16_t drive,
    ffssw_scan_cancel cancel, void *context, ffssw_index **out,
    uint64_t *skipped, ffssw_volume_cursor *cursor);
/* A generation publishes snapshot, cursor and metadata coverage together.
 * Fresh means caught up to a captured journal end, not continuous monitoring.
 * skipped independently reports incomplete metadata. Folder indexes are STATIC.
 * Refresh/rebuild serialize writers; existing queries retain their generation.
 * Failures preserve snapshot/cursor and mark stale or rebuild-required.
 * Rebuild explicitly replaces lost journal history with a fresh inventory.
 * Shutdown prevents publication, waits for an active writer and keeps queries
 * usable. Join callers before index_release; callbacks must not reenter updates.
 */
#define FFSSW_GENERATION_STATIC UINT32_C(0)
#define FFSSW_GENERATION_FRESH UINT32_C(1)
#define FFSSW_GENERATION_STALE UINT32_C(2)
#define FFSSW_GENERATION_REBUILD_REQUIRED UINT32_C(3)
#define FFSSW_GENERATION_SHUTDOWN UINT32_C(4)
typedef struct ffssw_generation {
    ffssw_volume_cursor cursor;
    uint64_t skipped;
    uint64_t generation;
    uint32_t state;
} ffssw_generation;
FFSSW_API ffssw_status ffssw_refresh(ffssw_index *, ffssw_scan_cancel, void *);
FFSSW_API ffssw_status ffssw_rebuild(ffssw_index *, ffssw_scan_cancel, void *);
FFSSW_API ffssw_status ffssw_get_generation(const ffssw_index *, ffssw_generation *);
FFSSW_API ffssw_status ffssw_shutdown(ffssw_index *);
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
FFSSW_API ffssw_status ffssw_checkpoint(const ffssw_index *, const uint16_t *path, size_t path_units);
FFSSW_API ffssw_status ffssw_restore_volume(uint16_t drive, const uint16_t *path, size_t path_units,
    ffssw_scan_cancel, void *context, ffssw_index **out, uint32_t *rebuilt);
/* Synchronous scan under caller credentials. Absolute local drive paths only.
 * Reparse roots are rejected; reparse descendants are listed but never followed.
 * skipped counts omitted subtrees/entries or interrupted directory listings.
 * OK and PARTIAL return an owned index; all other statuses return NULL.
 * PARTIAL means names may be missing. Live traversal is not a security sandbox:
 * concurrent renames/replacements can change the tree while it is being read.
 * Optional cancel callback runs on this thread; nonzero cancels with no index.
 * root_units excludes NUL; embedded NUL and lengths >= 32767 are invalid.
 */
FFSSW_API ffssw_status ffssw_open_folder(const uint16_t *root,
    size_t root_units, ffssw_scan_cancel cancel, void *context,
    ffssw_index **out, uint64_t *skipped);
#define FFSSW_MATCH_EXACT UINT32_C(0)
#define FFSSW_MATCH_IGNORE_CASE UINT32_C(1)

/* Literal basename substring, no normalization; empty matches all names.
 * IGNORE_CASE uses Windows ordinal comparison on fixed UTF-16 windows.
 * Results use raw unsigned UTF-16 basename order, then entry ID. IDs belong
 * only to the pinned snapshot. The synthetic root is excluded from hits.
 * Create copies term (NULL permitted only with zero units) and pins the index;
 * releasing index first is supported. On failure *out is NULL when provided.
 */
FFSSW_API ffssw_status ffssw_query_create(const ffssw_index *index,
    const uint16_t *term, size_t term_units, uint32_t mode, ffssw_query **out);
/* Caller supplies positive capacity. Successful exhaustion writes zero IDs.
 * CANCELLED sets written to zero; ignore buffer contents on any error.
 * Queries have one reader: next/path_copy calls must not overlap. Only cancel
 * may race a reader. Cancellation is permanent and cooperative. Join all
 * callers before release. Distinct queries may read the same index concurrently.
 */
FFSSW_API ffssw_status ffssw_query_next(ffssw_query *query,
    ffssw_entry_id *ids, size_t capacity, size_t *written);
FFSSW_API void ffssw_query_cancel(ffssw_query *query);
/* Copy a relative path with backslash separators, including trailing NUL.
 * required includes NUL. NULL buffer with zero capacity measures the path and
 * returns BUFFER_TOO_SMALL. Short buffers are untouched. Root ID zero yields
 * an empty path. A caller must use IDs from this query's snapshot.
 */
FFSSW_API ffssw_status ffssw_path_copy(const ffssw_query *query,
    ffssw_entry_id id, uint16_t *buffer, size_t capacity, size_t *required);
/* NULL releases/cancellation are harmless. Other pointers must be live handles
 * returned by this library. Double release and concurrent release are invalid.
 */
FFSSW_API void ffssw_query_release(ffssw_query *query);
FFSSW_API void ffssw_index_release(ffssw_index *index);

#ifdef __cplusplus
}
#endif

#endif
