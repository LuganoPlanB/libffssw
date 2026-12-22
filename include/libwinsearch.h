#ifndef LIBWINSEARCH_H
#define LIBWINSEARCH_H

#include <stdint.h>

#ifdef WINSEARCH_BUILDING_DLL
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

#define WINSEARCH_ABI_VERSION UINT32_C(1)

/* Write ABI version 1 to caller-owned storage. NULL returns INVALID_ARGUMENT.
 * No allocation or ownership transfer occurs. Exceptions never cross this ABI;
 * allocation failures map to OUT_OF_MEMORY, other exceptions to INTERNAL_ERROR.
 *
 * API conventions for future operations: handles are opaque and released only
 * through their matching library function. Caller buffers remain caller-owned;
 * the DLL never frees them. UTF-16 lengths count 16-bit code units explicitly,
 * rather than bytes or Unicode characters. No string or handle APIs exist yet.
 */
WINSEARCH_API winsearch_status winsearch_get_abi_version(uint32_t *out);

#ifdef __cplusplus
}
#endif

#endif
