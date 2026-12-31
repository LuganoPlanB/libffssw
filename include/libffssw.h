/** @file libffssw.h
 * @brief The Fastest File System Search in the West. Linux and Windows, C ABI 2.
 *
 * Count string lengths in UTF-16 code units. Omit the terminator from input lengths.
 * Linux filename inputs and copied results use reversible surrogate escaping:
 * valid UTF-8 is ordinary UTF-16, and each undecodable byte 80-FF is an isolated
 * DC80-DCFF unit. Valid surrogate pairs take precedence. Other unpaired units,
 * embedded NUL and noncanonical escaped aliases are invalid. No normalization
 * or locale conversion occurs. Backslash is ordinary Linux filename data.
 * You own the buffers you pass in. Use the matching release function for each handle.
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
#elif !defined(_WIN32)
#define FFSSW_API __attribute__((visibility("default")))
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
#define FFSSW_CANCELLED ((ffssw_status)5) /**< The caller cancelled the operation. */
#define FFSSW_IO_ERROR ((ffssw_status)6) /**< Filesystem or journal operation failed. */
#define FFSSW_PARTIAL ((ffssw_status)7) /**< Usable result with incomplete coverage. Check skipped. */
#define FFSSW_UNSUPPORTED ((ffssw_status)8) /**< Provider or operation unavailable. */
#define FFSSW_ACCESS_DENIED ((ffssw_status)9) /**< Insufficient access or unsafe checkpoint location. */
#define FFSSW_STALE ((ffssw_status)10) /**< Generation is not fresh. */
#define FFSSW_REBUILD_REQUIRED ((ffssw_status)11) /**< Linux observation continuity or Windows journal replay was lost. Rebuild the index. */
#define FFSSW_SHUTDOWN ((ffssw_status)12) /**< Publication has stopped. */

#define FFSSW_ABI_VERSION UINT32_C(2) /**< Version expected by this header. */

/** Explicit live root. Descriptors are borrowed, never transferred. */
typedef struct ffssw_root {
    uint32_t kind; /**< One of the FFSSW_ROOT_* constants. */
    int32_t value; /**< Full directory descriptor or ASCII drive letter. */
} ffssw_root;
#define FFSSW_ROOT_DIRECTORY_FD UINT32_C(1) /**< Linux directory descriptor. */
#define FFSSW_ROOT_DRIVE_LETTER UINT32_C(2) /**< Windows ASCII drive letter. */
/** @cond */
#if defined(_MSC_VER) && !defined(__cplusplus)
#define FFSSW_INLINE __inline
#else
#define FFSSW_INLINE inline
#endif
/** @endcond */
/** Construct a Linux root without taking ownership or validating it.
 * @param[in] fd Full nonnegative directory descriptor, including zero.
 * @return Tagged root to pass by value to open or restore.
 */
static FFSSW_INLINE ffssw_root ffssw_root_directory_fd(int32_t fd) {
    ffssw_root root = {FFSSW_ROOT_DIRECTORY_FD, fd};
    return root;
}
/** Construct a Windows root without validating it.
 * @param[in] letter One ASCII drive letter, A-Z or a-z.
 * @return Tagged root to pass by value to open or restore.
 */
static FFSSW_INLINE ffssw_root ffssw_root_drive_letter(int32_t letter) {
    ffssw_root root = {FFSSW_ROOT_DRIVE_LETTER, letter};
    return root;
}
#undef FFSSW_INLINE

/** @brief Check the loaded library against FFSSW_ABI_VERSION.
 *
 * @param[out] out Receives the ABI version.
 * @return FFSSW_OK or FFSSW_INVALID_ARGUMENT for NULL.
 */
FFSSW_API ffssw_status ffssw_get_abi_version(uint32_t *out);

/** @brief Get the version built into the loaded library.
 *
 * Matches CMake package metadata and, on Windows, the DLL version resource. Release builds
 * use the version supplied to CMake as FFSSW_VERSION. Development builds use
 * the same setting, which defaults to "0.1.0" and carries no revision suffix.
 * Concurrent callers may read the string.
 *
 * @return Immutable NUL-terminated UTF-8 owned by the library until it unloads.
 * The caller must not free it.
 */
FFSSW_API const char *ffssw_get_version(void);

/** @brief Get the stable name of a status, such as "FFSSW_OK".
 *
 * @param[in] status A status code. Unrecognized codes yield "FFSSW_UNKNOWN_STATUS".
 * @return Immutable NUL-terminated UTF-8 owned by the library until it unloads.
 * The caller must not free it. Concurrent callers may read the string.
 */
FFSSW_API const char *ffssw_status_string(ffssw_status status);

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

/** @defgroup volume Live roots and updates
 * @{
 */
/** Journal position scoped to one volume and journal instance. */
typedef struct ffssw_volume_cursor {
    uint64_t volume_serial; /**< Volume identity. */
    uint64_t journal_id; /**< USN journal instance. */
    int64_t next_usn; /**< Next journal position to read. */
} ffssw_volume_cursor;
/** @brief Index a Linux directory tree or a trusted local Windows NTFS volume.
 *
 * Windows requires volume access and an active USN journal. The library never requests elevation or changes the journal.
 * Linux borrows a directory fd and retains a private close-on-exec reference.
 * Enumeration offsets are independent. Descendant symlinks are not followed.
 * The scanner checks directory listings for hard links. It can miss names if access fails, a parent is missing or a reparse point blocks traversal.
 * Call ffssw_refresh() after the initial scan to pick up changes that happened during it.
 * @warning Volume metadata can reveal otherwise hidden names. Keep the index private.
 *
 * @param[in] root Explicit directory fd on Linux or ASCII drive letter on Windows.
 * A platform mismatch or invalid value returns FFSSW_INVALID_ARGUMENT.
 * @param[in] cancel Optional polling callback or NULL.
 * @param[in] context User data passed to cancel.
 * @param[out] out Owned index on success or partial success, otherwise NULL.
 * @param[out] skipped Count of omitted entries, subtrees or incomplete listings.
 * @param[out] cursor Windows journal position captured before ingestion; zero on Linux.
 * @return FFSSW_OK or FFSSW_PARTIAL with an index, otherwise an error code.
 */
FFSSW_API ffssw_status ffssw_open_volume(ffssw_root root,
    ffssw_scan_cancel cancel, void *context, ffssw_index **out,
    uint64_t *skipped, ffssw_volume_cursor *cursor);
#define FFSSW_GENERATION_STATIC UINT32_C(0) /**< Fixed folder snapshot. */
#define FFSSW_GENERATION_FRESH UINT32_C(1) /**< Observed through a Linux scan boundary or Windows journal end. */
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
/** @brief Reconcile Linux directory changes or replay a captured Windows journal end.
 *
 * Only one writer runs at a time. If the update fails, the previous snapshot and cursor remain available.
 * Existing queries still see their original results. Check the index state with ffssw_get_generation().
 *
 * @param[in] index Live Linux tree or Windows NTFS index.
 * @param[in] cancel Optional polling callback or NULL.
 * @param[in] context User data passed to cancel.
 * @return FFSSW_OK or FFSSW_PARTIAL on publication, otherwise a status code.
 */
FFSSW_API ffssw_status ffssw_refresh(ffssw_index *index, ffssw_scan_cancel cancel, void *context);
/** @brief Scan the complete selected tree or volume after a continuity gap.
 *
 * Only one writer runs at a time. If the update fails, the previous snapshot and cursor remain available.
 * Existing queries still see their original results. Check the index state with ffssw_get_generation().
 *
 * @param[in] index Live Linux tree or Windows NTFS index.
 * @param[in] cancel Optional polling callback or NULL.
 * @param[in] context User data passed to cancel.
 * @return FFSSW_OK or FFSSW_PARTIAL on publication, otherwise a status code.
 */
FFSSW_API ffssw_status ffssw_rebuild(ffssw_index *index, ffssw_scan_cancel cancel, void *context);
/** @brief Read the current state and coverage together.
 *
 * Folder snapshots stay fixed. A fresh live snapshot may still have missing names. Call ffssw_refresh() to see later changes.
 *
 * @param[in] index Folder or volume index.
 * @param[out] out Caller-owned metadata.
 * @return FFSSW_OK or an error code.
 */
FFSSW_API ffssw_status ffssw_get_generation(const ffssw_index *index, ffssw_generation *out);

#define FFSSW_STATS_V1_SIZE UINT32_C(32) /**< Size in bytes of the version 1 statistics fields. */
/** Statistics for the currently published snapshot. */
typedef struct ffssw_stats {
    uint32_t size; /**< Set to the byte size of the available buffer before calling. */
    uint32_t state; /**< One of the FFSSW_GENERATION_* values. */
    uint64_t generation; /**< Publication number for this index. */
    uint64_t entries; /**< Searchable entries, excluding the synthetic root. */
    uint64_t logical_storage_bytes; /**< Logical storage for the current snapshot. */
} ffssw_stats;

/** @brief Read the current index state and snapshot statistics together.
 *
 * A refresh may change the state before publishing a new generation. The generation,
 * entry count and logical storage always describe the same published snapshot.
 * Logical storage includes used entry records (including the synthetic root), the
 * UTF-16 name arena contents and ordered IDs. It excludes unused capacity,
 * container and allocator overhead, the source, and queries and their pinned snapshots.
 *
 * @param[in] index Folder or volume index. May be read concurrently with updates.
 * @param[in,out] out Caller-owned record with its size initialized. The first
 * sizeof(uint32_t) bytes must be readable. Sizes below FFSSW_STATS_V1_SIZE are
 * rejected. Only the version 1 fields are written, and size is preserved.
 * @return FFSSW_OK on success or an error code with the record left untouched.
 */
FFSSW_API ffssw_status ffssw_get_stats(const ffssw_index *index, ffssw_stats *out);
/** @brief Stop updates and wait for the current writer to finish.
 *
 * Queries still work. Wait for all calls to finish before releasing the index.
 *
 * @param[in] index Live Linux tree or Windows NTFS index.
 * @return FFSSW_OK on success or FFSSW_UNSUPPORTED for folder indexes.
 */
FFSSW_API ffssw_status ffssw_shutdown(ffssw_index *index);
/** @} */

/** @defgroup cache Private checkpoints
 * @{
 */
/** @brief Save a fresh live snapshot with its provider binding and skipped count.
 *
 * On Windows, use an existing private directory owned by the process user with only that user
 * in its DACL, and a local path without reparse points. Keep other processes running under your account
 * from changing this path during the save. The checksum detects corruption but cannot authenticate the file.
 * Oversized saves return FFSSW_INVALID_ARGUMENT before replacement. Saving is always explicit.
 * Linux requires an absolute local path with a private user-owned parent; no symlinks.
 * On Linux, static indexes return FFSSW_UNSUPPORTED. Nonfresh live generations return FFSSW_STALE.
 * On Windows, all nonfresh generations (including static indexes) return FFSSW_STALE.
 *
 * @param[in] index Volume index.
 * @param[in] path Absolute local checkpoint filename without embedded NUL.
 * @param[in] path_units UTF-16 length excluding NUL.
 * @return FFSSW_OK, FFSSW_STALE, FFSSW_ACCESS_DENIED or another error code.
 */
FFSSW_API ffssw_status ffssw_checkpoint(const ffssw_index *index, const uint16_t *path, size_t path_units);
/** @brief Load a checkpoint and apply changes before returning the index.
 *
 * Use the private location required by ffssw_checkpoint(). Unsafe permissions fail with FFSSW_ACCESS_DENIED.
 * Missing, corrupt, incompatible or stale checkpoints trigger a fresh inventory.
 * Linux verifies the current accessible namespace with a full traversal before reusing a catalogue.
 * The file and working storage must fit in 512 MiB together. Check the skipped count with ffssw_get_generation().
 *
 * @param[in] root Explicit caller-selected root, as for ffssw_open_volume().
 * @param[in] path Absolute local checkpoint filename without embedded NUL.
 * @param[in] path_units UTF-16 length excluding NUL.
 * @param[in] cancel Optional polling callback or NULL.
 * @param[in] context User data passed to cancel.
 * @param[out] out Owned index on success or partial success, otherwise NULL.
 * @param[out] rebuilt On success, 1 for a fresh inventory and 0 for validated checkpoint reuse/replay.
 * @return FFSSW_OK or FFSSW_PARTIAL with an index, otherwise an error code.
 */
FFSSW_API ffssw_status ffssw_restore_volume(ffssw_root root, const uint16_t *path, size_t path_units,
    ffssw_scan_cancel cancel, void *context, ffssw_index **out, uint32_t *rebuilt);
/** @} */

/** @defgroup folder Folder scanning
 * @{
 */
/** @brief Scan a local folder and its descendants using your permissions.
 *
 * The scan runs on the calling thread and returns a static snapshot without a
 * retained live source. Refresh, rebuild and shutdown are unsupported for it.
 * Windows rejects a reparse point at the root and lists nested reparse points
 * without following them. Linux rejects symlinks in every root component and
 * lists descendant symlinks as leaves without following them.
 * Moving or replacing files during a scan can change the results. Cancelling the scan returns no index.
 * @note FFSSW_PARTIAL still transfers ownership. Release the index even if you reject incomplete results.
 *
 * @param[in] root Windows: absolute local drive directory. Linux: absolute or
 * relative path, resolved from the caller's current directory without changing
 * it; reversible filename encoding as described above. No embedded NUL.
 * @param[in] root_units UTF-16 length excluding NUL. Windows requires below 32767;
 * Linux accepts longer paths subject to allocation and filesystem limits.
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

/** @brief Start a search on the current snapshot and copy the search term.
 *
 * The query searches names without Unicode normalization. Case-insensitive
 * searches compare fixed-length UTF-16 substrings using Windows ordinal rules
 * on Windows and ASCII-only folding on Linux. Linux terms use the canonical
 * reversible filename encoding, including isolated byte escapes.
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

#define FFSSW_QUERY_FILES_ONLY UINT32_C(1) /**< Require a known file kind. */
#define FFSSW_QUERY_DIRECTORIES_ONLY UINT32_C(2) /**< Require a known directory kind. */
#define FFSSW_QUERY_FULL_PATH UINT32_C(4) /**< Search the root-relative path. */
#define FFSSW_QUERY_WILDCARD UINT32_C(8) /**< Match each term as a whole-text wildcard pattern. */
#define FFSSW_QUERY_REGEX UINT32_C(16) /**< Match each term as a bounded regular expression. */
/** Size of the version 1 query options in bytes (36 on 32-bit ARM, 48 on 64-bit targets). */
#if UINTPTR_MAX == UINT32_MAX
#define FFSSW_QUERY_OPTIONS_V1_SIZE UINT32_C(36)
#else
#define FFSSW_QUERY_OPTIONS_V1_SIZE UINT32_C(48)
#endif
#define FFSSW_QUERY_AND UINT32_C(0) /**< Every term must match. */
#define FFSSW_QUERY_OR UINT32_C(1) /**< At least one term must match. */
#define FFSSW_QUERY_MAX_TERMS UINT32_C(32) /**< Maximum term descriptors per query. */
#define FFSSW_QUERY_MAX_TERM_UNITS UINT32_C(32767) /**< Maximum UTF-16 units per term. */
#define FFSSW_QUERY_MAX_PATTERN_UNITS UINT32_C(256) /**< Maximum UTF-16 units per pattern. */

/** One borrowed UTF-16 term. The query flags select the interpretation. */
typedef struct ffssw_query_term {
    const uint16_t *text; /**< Literal substring or pattern. May be NULL if units is zero. */
    size_t units; /**< Number of UTF-16 units, excluding any terminator. */
} ffssw_query_term;

/** Options for combining search terms with optional filters. */
typedef struct ffssw_query_options {
    uint32_t size; /**< Set to the available byte size. */
    uint32_t flags; /**< Combine FFSSW_QUERY_* flags with bitwise OR. */
    uint32_t mode; /**< FFSSW_MATCH_EXACT or FFSSW_MATCH_IGNORE_CASE. */
    uint32_t reserved; /**< Set to zero. */
    const ffssw_query_term *terms; /**< Borrowed array of terms. */
    uint32_t term_count; /**< Number of terms, up to FFSSW_QUERY_MAX_TERMS. */
    uint32_t combination; /**< FFSSW_QUERY_AND or FFSSW_QUERY_OR. */
    const uint16_t *extension; /**< Borrowed final extension, without the dot. */
    size_t extension_units; /**< UTF-16 units. Zero disables extension filtering. */
} ffssw_query_options;

/** @brief Combine search terms with optional kind, extension and path filters.
 *
 * A kind filter excludes unknown kinds. Without a kind filter, all searchable
 * kinds qualify. The synthetic root never qualifies. The final extension is the
 * part of the basename after its last dot. A lone leading dot and a trailing
 * dot yield no extension. The filter also applies to directory and unknown
 * basenames. Extension input cannot contain a dot, slash or NUL. Windows also
 * rejects backslash. Linux accepts it as data and requires canonical reversible
 * filename encoding in extensions and terms, including patterns.
 *
 * With FFSSW_QUERY_FULL_PATH each term is matched against the path returned by
 * ffssw_path_copy(), with Windows backslashes or Linux slashes and without a
 * drive or root prefix.
 * The case mode applies to term and extension comparison. An empty term list
 * imposes no text constraint in either combination mode. An empty literal term
 * matches every target, so it always satisfies an OR group. Repeated terms do not
 * repeat results. The cursor preserves the snapshot's normal result order.
 *
 * With FFSSW_QUERY_WILDCARD, each term matches the entire target. `*` matches
 * zero or more UTF-16 code units and `?` matches one. Neither crosses a path
 * separator. Windows path mode accepts both `\` and `/` as separators;
 * Linux recognizes only `/`, leaving backslash as data. A
 * backtick escapes `*`, `?` or another backtick. An empty pattern matches
 * only empty text. The case mode applies to single code units in patterns.
 * Invalid escapes, embedded NUL and lengths over FFSSW_QUERY_MAX_PATTERN_UNITS
 * are invalid. Matching checks cancellation and uses no backtracking.
 *
 * With FFSSW_QUERY_REGEX, each term matches a substring. The subset accepts
 * literals, `.` for any UTF-16 code unit, `?`, `*` and `+` after an atom, and
 * `^` and `$` anchors at the start and end. Use a backslash to escape regex
 * punctuation. Regex and wildcards use the same pattern limits and case rules.
 * These flags are mutually exclusive. Builds without FFSSW_ENABLE_REGEX return
 * FFSSW_UNSUPPORTED for regex. See the API guide for the full subset.
 *
 * Keep the options, term descriptors and strings readable until this call
 * returns. The query owns the copies it needs. Cancel with ffssw_query_cancel().
 *
 * @param[in] index Folder or volume index.
 * @param[in] options Caller-owned options. At least the size field must be
 * readable. Sizes below FFSSW_QUERY_OPTIONS_V1_SIZE, unknown flags and both
 * kind flags together are invalid. Additional bytes are ignored. A nonzero
 * term count requires a term array. Counts and lengths above their limits
 * are invalid, as are unknown combination modes.
 * @param[out] out Receives the owned query or NULL on failure.
 * @return FFSSW_OK or an error code.
 */
FFSSW_API ffssw_status ffssw_query_create_ex(const ffssw_index *index,
    const ffssw_query_options *options, ffssw_query **out);
/** @brief Read one page of matching IDs.
 *
 * Ignore buffer contents on error. Do not overlap reads or path copies on the same query. Separate queries may read concurrently.
 * If an extended query returns FFSSW_OUT_OF_MEMORY while reading a page, a
 * retry starts at the same cursor position. A cancelled query cannot resume.
 * Pattern queries return FFSSW_INVALID_ARGUMENT with zero written if a
 * target to match exceeds FFSSW_QUERY_MAX_TERM_UNITS UTF-16 code units.
 *
 * @param[in,out] query Single-reader cursor.
 * @param[out] ids Caller-owned ID array.
 * @param[in] capacity Positive number of IDs that fit.
 * @param[out] written IDs returned. Zero with FFSSW_OK means exhaustion.
 * @return FFSSW_OK, FFSSW_CANCELLED with zero written, or another error.
 */
FFSSW_API ffssw_status ffssw_query_next(ffssw_query *query,
    ffssw_entry_id *ids, size_t capacity, size_t *written);
/** @brief Ask the reader to stop. You cannot resume a cancelled query.
 *
 * You can call this while another thread reads results. Wait for both calls to finish before release.
 *
 * @param[in] query Query or NULL.
 */
FFSSW_API void ffssw_query_cancel(ffssw_query *query);
/** @brief Measure or copy a relative path with platform separators.
 *
 * If the buffer is too small, the library leaves it untouched. Retry with the reported capacity.
 * Separators are backslashes on Windows and slashes on Linux. Linux results
 * retain the reversible byte escapes described in this header.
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

/** @brief Measure or copy a basename from the snapshot pinned by a query.
 *
 * This uses the same buffer convention as ffssw_path_copy(). Insufficient
 * capacity leaves the buffer untouched. The name remains available after
 * refreshing or releasing the index. Do not overlap calls on the same query,
 * except for ffssw_query_cancel().
 *
 * @param[in] query Query that supplied the ID.
 * @param[in] id Snapshot-local ID. Root ID zero yields an empty name.
 * @param[out] buffer Destination or NULL for measurement.
 * @param[in] capacity Buffer size in UTF-16 units. Use zero for measurement.
 * @param[out] required Units including the trailing NUL. Zero on invalid arguments.
 * @return FFSSW_OK on copy, FFSSW_BUFFER_TOO_SMALL on measurement or insufficient
 * space, or FFSSW_INVALID_ARGUMENT for an invalid pointer, capacity or ID.
 */
FFSSW_API ffssw_status ffssw_name_copy(const ffssw_query *query,
    ffssw_entry_id id, uint16_t *buffer, size_t capacity, size_t *required);

#define FFSSW_INVENTORY_INFO_V1_SIZE UINT32_C(56)
#define FFSSW_INVENTORY_ENTRY_V1_SIZE UINT32_C(72)
#define FFSSW_INVENTORY_KIND_UNKNOWN UINT32_C(0)
#define FFSSW_INVENTORY_KIND_FILE UINT32_C(1)
#define FFSSW_INVENTORY_KIND_DIRECTORY UINT32_C(2)
#define FFSSW_INVENTORY_HAS_IDENTITY UINT32_C(1)
#define FFSSW_INVENTORY_HAS_NATIVE_ATTRIBUTES UINT32_C(2)
#define FFSSW_INVENTORY_HAS_FILE_SIZE UINT32_C(4)
#define FFSSW_INVENTORY_HAS_MODIFIED_TIME UINT32_C(8)
#define FFSSW_INVENTORY_REGULAR_FILE UINT32_C(16)

/** Generation and coverage captured atomically with an inventory cursor. */
typedef struct ffssw_inventory_info {
    uint32_t size; /**< Set to the available byte size. */
    uint32_t state; /**< FFSSW_GENERATION_* at the time of pinning. */
    uint64_t generation; /**< Publication number within this index. */
    uint64_t skipped; /**< Coverage omissions in this generation. */
    uint64_t entries; /**< Total names in the cursor, excluding the synthetic root. */
    ffssw_volume_cursor cursor; /**< NTFS replay position, or zero. */
} ffssw_inventory_info;

/** Opaque source identity. Compare all fields within the documented source scope. */
typedef struct ffssw_object_identity {
    uint64_t scope;
    uint64_t low;
    uint64_t high;
} ffssw_object_identity;

/** Information about a named occurrence in the cursor's pinned snapshot. */
typedef struct ffssw_inventory_entry {
    uint32_t size; /**< Set to the available byte size. */
    uint32_t flags; /**< FFSSW_INVENTORY_HAS_* and FFSSW_INVENTORY_REGULAR_FILE. */
    ffssw_entry_id parent; /**< Snapshot-local parent ID, zero for a direct child of the root. */
    uint32_t name_units; /**< Basename length in UTF-16 units, excluding the trailing NUL. */
    uint32_t kind; /**< FFSSW_INVENTORY_KIND_*. File kind includes non-directory special entries. */
    uint32_t native_attributes; /**< Linux st_mode or Windows file attributes. */
    ffssw_object_identity identity; /**< Hard links share identity where the source knows it. */
    uint64_t file_size; /**< Observed regular file size in bytes. */
    int64_t modified_seconds; /**< Observed modification time, seconds since the Unix epoch. */
    uint32_t modified_nanoseconds; /**< Fraction of a second, in [0, 999999999]. */
    uint32_t reserved; /**< Set to zero by the library. */
} ffssw_inventory_entry;

/** @brief Pin the current generation for bounded enumeration.
 *
 * Use ffssw_query_next() to page through every named occurrence in the
 * normal ordinal order. Use ffssw_path_copy() and ffssw_name_copy() for
 * reversible root-relative paths and names. The cursor survives refresh,
 * shutdown and index release. A stale or partial inventory can be read;
 * inspect its captured state and skipped count before reconciling names.
 *
 * info and out are required. Initialize info->size to at least
 * FFSSW_INVENTORY_INFO_V1_SIZE. On success only the V1 prefix is written.
 * On failure info stays untouched and out, if provided, receives NULL.
 * Release the returned cursor with ffssw_query_release().
 */
FFSSW_API ffssw_status ffssw_inventory_open(const ffssw_index *index,
    ffssw_inventory_info *info, ffssw_query **out);

/** @brief Read pinned information for a named entry on any query.
 *
 * ID zero and out-of-range IDs are invalid. Initialize out->size to at
 * least FFSSW_INVENTORY_ENTRY_V1_SIZE. Only the V1 prefix is written on
 * success. Absent fields are zero and must be checked via flags. Metadata
 * reflects the provider's recorded observations, including entries
 * retained from earlier listings. Cache restores can lack metadata.
 * FFSSW_INVENTORY_REGULAR_FILE is meaningful when native attributes are
 * present. It excludes symlinks, Windows reparse points and special files.
 *
 * Compare identities on the same selected source and within the same
 * snapshot. Linux identities can change across publications. On NTFS, the
 * identity retains the full file reference including the sequence number.
 */
FFSSW_API ffssw_status ffssw_inventory_get_entry(const ffssw_query *query,
    ffssw_entry_id id, ffssw_inventory_entry *out);

/** Single-reader cursor for one publication transition. */
typedef struct ffssw_change_cursor ffssw_change_cursor;

#define FFSSW_CHANGE_INFO_V1_SIZE UINT32_C(80)
#define FFSSW_CHANGES_RECONCILE UINT32_C(1)
#define FFSSW_CHANGES_VERIFY_CONTENT UINT32_C(2)
#define FFSSW_CHANGES_STATIC UINT32_C(4)
#define FFSSW_CHANGES_GAP UINT32_C(8)
#define FFSSW_CHANGES_PARTIAL UINT32_C(16)
#define FFSSW_CHANGES_UNCONFIRMED UINT32_C(32)
#define FFSSW_CHANGES_LIMIT UINT32_C(64)

#define FFSSW_CHANGE_CREATE UINT32_C(1)
#define FFSSW_CHANGE_WRITE UINT32_C(2)
#define FFSSW_CHANGE_RENAME UINT32_C(3)
#define FFSSW_CHANGE_REMOVE UINT32_C(4)

/** Whether the transition can be replayed and the coverage of its destination. */
typedef struct ffssw_change_info {
    uint32_t size; /**< Set to the available byte size. */
    uint32_t flags; /**< FFSSW_CHANGES_* flags. */
    uint64_t from_generation; /**< Prior cursor's generation, or zero when absent. */
    uint64_t hints; /**< Number of change records available. */
    ffssw_inventory_info inventory; /**< The pinned destination's full generation information. */
} ffssw_change_info;

/** One path-level hint. Resolve IDs against their respective inventories. */
typedef struct ffssw_change {
    uint32_t kind; /**< One of FFSSW_CHANGE_*. */
    ffssw_entry_id before; /**< ID on the prior inventory, or zero for create. */
    ffssw_entry_id after; /**< ID on the current inventory, or zero for remove. */
    uint32_t reserved; /**< Set to zero by the library. */
} ffssw_change;

/** @brief Compare a pinned inventory with the current publication.
 *
 * previous is the source-bound generation token and must be an inventory
 * cursor from this open index. Retain it until its hints have been applied.
 * A NULL, foreign, or missed token, a rebuild, incomplete coverage, and a
 * static root return FFSSW_OK with FFSSW_CHANGES_RECONCILE and no hints.
 * FFSSW_CHANGES_PARTIAL means one or both inventories have omissions.
 * Only a confirmed complete inventory permits reconciliation of absences.
 * Static indexes must be reopened to observe later filesystem changes.
 *
 * Hints describe final path changes between observations, with removals
 * first, then renames and upserts. An observed rename may be expressed
 * as removal and creation if identity is ambiguous. A WRITE is an upsert,
 * including a replacement at the same path or an observed metadata change.
 * Reread current eligible content on create, write and rename.
 * FFSSW_CHANGES_VERIFY_CONTENT requires independent content validation of
 * all current eligible paths, including those absent from the hint page.
 * Native journal hints also describe observations, without a content hash
 * or a point-in-time filesystem guarantee.
 *
 * info, current and out are required. Initialize info->size to at least
 * FFSSW_CHANGE_INFO_V1_SIZE. Only the V1 prefix is written on success.
 * On failure info stays untouched and both supplied handles receive NULL.
 * cancel is optional. Release current with ffssw_query_release() and out
 * with ffssw_changes_release(). The new inventory can be the next token.
 */
FFSSW_API ffssw_status ffssw_changes_open(const ffssw_index *index,
    const ffssw_query *previous, ffssw_scan_cancel cancel, void *context,
    ffssw_change_info *info, ffssw_query **current, ffssw_change_cursor **out);
/** Read a bounded page. Zero written with FFSSW_OK means exhaustion. */
FFSSW_API ffssw_status ffssw_changes_next(ffssw_change_cursor *cursor,
    ffssw_change *records, size_t capacity, size_t *written);
/** Permanently cancel paging. May be called while a page is being read. */
FFSSW_API void ffssw_changes_cancel(ffssw_change_cursor *cursor);
/** Release a cursor after its calls finish. Accepts NULL. */
FFSSW_API void ffssw_changes_release(ffssw_change_cursor *cursor);

/** @brief Release an owned query.
 *
 * Wait for all calls to finish. Release each handle only once.
 *
 * @param[in] query Live handle or NULL.
 */
FFSSW_API void ffssw_query_release(ffssw_query *query);
/** @brief Release an owned index.
 *
 * Wait for all calls to finish. Release each handle only once. Existing queries retain their snapshots.
 *
 * @param[in] index Live handle or NULL.
 */
FFSSW_API void ffssw_index_release(ffssw_index *index);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
