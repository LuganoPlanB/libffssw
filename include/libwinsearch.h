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
