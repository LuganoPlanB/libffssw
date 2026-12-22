/** @file libffssw.h
 * @brief The Fastest File System Search in the West. Windows x64, C ABI 1.
 *
 * Strings use UTF-16 code units. Input lengths exclude the terminator.
 * Callers retain their buffers. Only library release functions destroy handles.
 * Exceptions never cross the ABI. Allocation failures map to FFSSW_OUT_OF_MEMORY
 * and unexpected exceptions to FFSSW_INTERNAL_ERROR.
 */
#ifndef LIBFFSSW_H
#define LIBFFSSW_H

#include <stdint.h>
#include <stddef.h>

/** @cond */
#if defined(FFSSW_STATIC)
#define FFSSW_API
#elif defined(FFSSW_BUILDING_DLL)
#define FFSSW_API __declspec(dllexport)
#else
#define FFSSW_API __declspec(dllimport)
#endif

/** @endcond */
#ifdef __cplusplus
extern "C" {
#endif

/** @defgroup status Status and ABI
 * @{
 */
/** Signed result code. Compare against the named constants. */
typedef int32_t ffssw_status;
#define FFSSW_OK ((ffssw_status)0) /**< Operation succeeded. */
#define FFSSW_INVALID_ARGUMENT ((ffssw_status)1) /**< Invalid pointer, length, path, ID or option. */
#define FFSSW_OUT_OF_MEMORY ((ffssw_status)2) /**< Allocation failed. */
#define FFSSW_INTERNAL_ERROR ((ffssw_status)3) /**< Unexpected internal failure. */
#define FFSSW_BUFFER_TOO_SMALL ((ffssw_status)4) /**< Measure or retry with the required capacity. */
#define FFSSW_CANCELLED ((ffssw_status)5) /**< Caller requested cancellation. */
#define FFSSW_IO_ERROR ((ffssw_status)6) /**< Filesystem or journal operation failed. */
#define FFSSW_PARTIAL ((ffssw_status)7) /**< Usable result with incomplete coverage. Check skipped. */
#define FFSSW_UNSUPPORTED ((ffssw_status)8) /**< Provider or operation unavailable. */
#define FFSSW_ACCESS_DENIED ((ffssw_status)9) /**< Insufficient access or unsafe checkpoint location. */
#define FFSSW_STALE ((ffssw_status)10) /**< Generation is not fresh. */
#define FFSSW_REBUILD_REQUIRED ((ffssw_status)11) /**< Journal history cannot be replayed. Rebuild the index. */
#define FFSSW_SHUTDOWN ((ffssw_status)12) /**< Publication has stopped. */

#define FFSSW_ABI_VERSION UINT32_C(1) /**< Version expected by this header. */

/** @brief Check the loaded DLL against FFSSW_ABI_VERSION.
 *
 * @param[out] out Receives the ABI version.
 * @return FFSSW_OK or FFSSW_INVALID_ARGUMENT for NULL.
 */
FFSSW_API ffssw_status ffssw_get_abi_version(uint32_t *out);

/** @} */

/** @defgroup handles Handles and lifetimes
 * @{
 */
/** Opaque index. Release with ffssw_index_release(). */
typedef struct ffssw_index ffssw_index;
/** Single-reader cursor that keeps one snapshot alive. */
typedef struct ffssw_query ffssw_query;
/** Snapshot-local ID. Never reuse across generations. */
typedef uint32_t ffssw_entry_id;
/** Optional synchronous callback. Return nonzero to cancel. Do not reenter updates or shutdown from the callback. */
typedef int (*ffssw_scan_cancel)(void *context);
/** @} */

/** @defgroup volume NTFS volumes and updates
 * @{
 */
/** Journal position scoped to one volume and journal instance. */
typedef struct ffssw_volume_cursor {
    uint64_t volume_serial; /**< Volume identity. */
    uint64_t journal_id; /**< USN journal instance. */
    int64_t next_usn; /**< Next journal position to read. */
} ffssw_volume_cursor;
/** @brief Build a trusted local NTFS inventory.
 *
 * Requires volume access and an active USN journal. Never elevates or changes journal settings.
 * Directory listings reconcile hard links. Denied, unresolved or reparse subtrees can limit coverage.
 * Call ffssw_refresh() to catch up after ingestion.
 * @warning Volume metadata can reveal otherwise hidden names. Keep the index private.
 *
 * @param[in] drive One local ASCII drive letter, e.g. 'D'.
 * @param[in] cancel Optional polling callback or NULL.
 * @param[in] context User data passed to cancel.
 * @param[out] out Owned index on success or partial success, otherwise NULL.
 * @param[out] skipped Count of omitted entries, subtrees or incomplete listings.
 * @param[out] cursor Journal position captured before ingestion.
 * @return FFSSW_OK or FFSSW_PARTIAL with an index, otherwise an error code.
 */
FFSSW_API ffssw_status ffssw_open_volume(uint16_t drive,
    ffssw_scan_cancel cancel, void *context, ffssw_index **out,
    uint64_t *skipped, ffssw_volume_cursor *cursor);
#define FFSSW_GENERATION_STATIC UINT32_C(0) /**< Fixed folder snapshot. */
#define FFSSW_GENERATION_FRESH UINT32_C(1) /**< Caught up to a captured journal end. */
#define FFSSW_GENERATION_STALE UINT32_C(2) /**< Freshness is unconfirmed. */
#define FFSSW_GENERATION_REBUILD_REQUIRED UINT32_C(3) /**< A new inventory is required. */
#define FFSSW_GENERATION_SHUTDOWN UINT32_C(4) /**< No further updates can publish. */
/** Consistent snapshot of publication state. Freshness and coverage are independent. */
typedef struct ffssw_generation {
    ffssw_volume_cursor cursor; /**< Published replay position for NTFS. */
    uint64_t skipped; /**< Coverage omissions in this generation. */
    uint64_t generation; /**< Publication number for this index. */
    uint32_t state; /**< One of the FFSSW_GENERATION_* values. */
} ffssw_generation;
/** @brief Replay changes through a captured journal end.
 *
 * Writers serialize. Failure preserves the previous snapshot and cursor.
 * Existing queries keep their original generation. Use ffssw_get_generation() to check state.
 *
 * @param[in] index Live NTFS index.
 * @param[in] cancel Optional polling callback or NULL.
 * @param[in] context User data passed to cancel.
 * @return FFSSW_OK or FFSSW_PARTIAL on publication, otherwise a status code.
 */
FFSSW_API ffssw_status ffssw_refresh(ffssw_index *index, ffssw_scan_cancel cancel, void *context);
/** @brief Replace lost journal history with a new inventory.
 *
 * Writers serialize. Failure preserves the previous snapshot and cursor.
 * Existing queries keep their original generation. Use ffssw_get_generation() to check state.
 *
 * @param[in] index Live NTFS index.
 * @param[in] cancel Optional polling callback or NULL.
 * @param[in] context User data passed to cancel.
 * @return FFSSW_OK or FFSSW_PARTIAL on publication, otherwise a status code.
 */
FFSSW_API ffssw_status ffssw_rebuild(ffssw_index *index, ffssw_scan_cancel cancel, void *context);
/** @brief Read the current state and coverage together.
 *
 * Folder snapshots are static. Fresh NTFS snapshots can still have omissions and do not monitor subsequent changes automatically.
 *
 * @param[in] index Folder or volume index.
 * @param[out] out Caller-owned metadata.
 * @return FFSSW_OK or an error code.
 */
FFSSW_API ffssw_status ffssw_get_generation(const ffssw_index *index, ffssw_generation *out);
/** @brief Prevent publication and wait for an active writer.
 *
 * Queries remain usable. Join callers before releasing the index.
 *
 * @param[in] index Live NTFS index.
 * @return FFSSW_OK on success or FFSSW_UNSUPPORTED for folder indexes.
 */
FFSSW_API ffssw_status ffssw_shutdown(ffssw_index *index);
/** @} */

/** @defgroup cache Private checkpoints
 * @{
 */
/** @brief Save a fresh NTFS generation, including cursor and coverage.
 *
 * Use an existing private directory owned by the process user with only that user in its DACL.
 * The file and all ancestors must be local and free of reparse points. Exclude concurrent
 * same-user path changes. The checksum detects corruption and provides no authentication.
 * Oversized saves return FFSSW_INVALID_ARGUMENT before replacement. Saving is always explicit.
 *
 * @param[in] index Volume index.
 * @param[in] path Absolute local checkpoint filename without embedded NUL.
 * @param[in] path_units UTF-16 length excluding NUL.
 * @return FFSSW_OK, FFSSW_STALE, FFSSW_ACCESS_DENIED or another error code.
 */
FFSSW_API ffssw_status ffssw_checkpoint(const ffssw_index *index, const uint16_t *path, size_t path_units);
/** @brief Validate a checkpoint and catch up before publication.
 *
 * Use the private location required by ffssw_checkpoint(). Unsafe permissions fail with FFSSW_ACCESS_DENIED.
 * Missing, corrupt, incompatible or stale checkpoints trigger a fresh inventory.
 * Validation budgets 512 MiB for input and working storage together. Check coverage with ffssw_get_generation().
 *
 * @param[in] drive One local ASCII drive letter, e.g. 'D'.
 * @param[in] path Absolute local checkpoint filename without embedded NUL.
 * @param[in] path_units UTF-16 length excluding NUL.
 * @param[in] cancel Optional polling callback or NULL.
 * @param[in] context User data passed to cancel.
 * @param[out] out Owned index on success or partial success, otherwise NULL.
 * @param[out] rebuilt On success, 1 for a fresh inventory and 0 for checkpoint replay.
 * @return FFSSW_OK or FFSSW_PARTIAL with an index, otherwise an error code.
 */
FFSSW_API ffssw_status ffssw_restore_volume(uint16_t drive, const uint16_t *path, size_t path_units,
    ffssw_scan_cancel cancel, void *context, ffssw_index **out, uint32_t *rebuilt);
/** @} */

/** @defgroup folder Folder scanning
 * @{
 */
/** @brief Scan a local tree synchronously with caller credentials.
 *
 * Reparse roots are rejected. Reparse descendants are listed without traversal.
 * Concurrent changes can affect traversal. Cancellation returns no index.
 * @note FFSSW_PARTIAL still transfers ownership. Release the index even if you reject incomplete results.
 *
 * @param[in] root Absolute local drive directory without embedded NUL.
 * @param[in] root_units UTF-16 length excluding NUL, below 32767.
 * @param[in] cancel Optional polling callback or NULL.
 * @param[in] context User data passed to cancel.
 * @param[out] out Owned index on success or partial success, otherwise NULL.
 * @param[out] skipped Count of omitted entries, subtrees or incomplete listings.
 * @return FFSSW_OK or FFSSW_PARTIAL with an index, otherwise an error code.
 */
FFSSW_API ffssw_status ffssw_open_folder(const uint16_t *root,
    size_t root_units, ffssw_scan_cancel cancel, void *context,
    ffssw_index **out, uint64_t *skipped);
/** @} */

/** @defgroup search Search and paths
 * @{
 */
#define FFSSW_MATCH_EXACT UINT32_C(0) /**< Case-sensitive literal substring. */
#define FFSSW_MATCH_IGNORE_CASE UINT32_C(1) /**< Ordinal case-insensitive substring. */

/** @brief Copy a literal and pin the current snapshot.
 *
 * Matches basenames without normalization. Ignore-case compares fixed UTF-16 windows using Windows ordinal rules.
 * Results sort by raw unsigned UTF-16 basename, then ID. You may release the index after creation.
 *
 * @param[in] index A folder or volume index.
 * @param[in] term Literal UTF-16 substring. NULL is allowed for zero length.
 * @param[in] term_units Number of code units. Zero matches every entry except the synthetic root.
 * @param[in] mode FFSSW_MATCH_EXACT or FFSSW_MATCH_IGNORE_CASE.
 * @param[out] out Owned query or NULL on failure.
 * @return FFSSW_OK or an error code.
 */
FFSSW_API ffssw_status ffssw_query_create(const ffssw_index *index,
    const uint16_t *term, size_t term_units, uint32_t mode, ffssw_query **out);
/** @brief Read one page of matching IDs.
 *
 * Ignore buffer contents on error. Do not overlap reads or path copies on the same query. Separate queries may read concurrently.
 *
 * @param[in,out] query Single-reader cursor.
 * @param[out] ids Caller-owned ID array.
 * @param[in] capacity Positive number of IDs that fit.
 * @param[out] written IDs returned. Zero with FFSSW_OK means exhaustion.
 * @return FFSSW_OK, FFSSW_CANCELLED with zero written, or another error.
 */
FFSSW_API ffssw_status ffssw_query_next(ffssw_query *query,
    ffssw_entry_id *ids, size_t capacity, size_t *written);
/** @brief Permanently request cooperative cancellation.
 *
 * May race a reader. Wait for all callers before release.
 *
 * @param[in] query Query or NULL.
 */
FFSSW_API void ffssw_query_cancel(ffssw_query *query);
/** @brief Measure or copy a relative path with backslash separators.
 *
 * A short buffer is untouched. Retry with the reported capacity.
 *
 * @param[in] query Query that supplied the ID.
 * @param[in] id Snapshot-local ID. Root ID zero yields an empty path.
 * @param[out] buffer Destination or NULL for measurement.
 * @param[in] capacity Buffer size in UTF-16 units. Use zero for measurement.
 * @param[out] required Units including the trailing NUL.
 * @return FFSSW_OK on copy, FFSSW_BUFFER_TOO_SMALL on measurement or insufficient space, or an error.
 */
FFSSW_API ffssw_status ffssw_path_copy(const ffssw_query *query,
    ffssw_entry_id id, uint16_t *buffer, size_t capacity, size_t *required);
/** @brief Release an owned query.
 *
 * Join all callers first. Double release is invalid.
 *
 * @param[in] query Live handle or NULL.
 */
FFSSW_API void ffssw_query_release(ffssw_query *query);
/** @brief Release an owned index.
 *
 * Join all callers first. Double release is invalid. Existing queries retain their snapshots.
 *
 * @param[in] index Live handle or NULL.
 */
FFSSW_API void ffssw_index_release(ffssw_index *index);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
