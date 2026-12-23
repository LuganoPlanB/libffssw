/* ABI 1 from v0.2.1, e2204f43711e8735d27b5e13d456bc99c4fc7e6d. */
#include <libffssw.h>

#define VALUE(name, value) _Static_assert(name == value, #name)
#if FFSSW_ABI_VERSION == 2
VALUE(sizeof(ffssw_root), 8);
VALUE(offsetof(ffssw_root, kind), 0);
VALUE(offsetof(ffssw_root, value), 4);
#else
VALUE(FFSSW_ABI_VERSION, 1);
#endif
VALUE(FFSSW_OK, 0);
VALUE(FFSSW_INVALID_ARGUMENT, 1);
VALUE(FFSSW_OUT_OF_MEMORY, 2);
VALUE(FFSSW_INTERNAL_ERROR, 3);
VALUE(FFSSW_BUFFER_TOO_SMALL, 4);
VALUE(FFSSW_CANCELLED, 5);
VALUE(FFSSW_IO_ERROR, 6);
VALUE(FFSSW_PARTIAL, 7);
VALUE(FFSSW_UNSUPPORTED, 8);
VALUE(FFSSW_ACCESS_DENIED, 9);
VALUE(FFSSW_STALE, 10);
VALUE(FFSSW_REBUILD_REQUIRED, 11);
VALUE(FFSSW_SHUTDOWN, 12);
VALUE(FFSSW_GENERATION_STATIC, 0);
VALUE(FFSSW_GENERATION_FRESH, 1);
VALUE(FFSSW_GENERATION_STALE, 2);
VALUE(FFSSW_GENERATION_REBUILD_REQUIRED, 3);
VALUE(FFSSW_GENERATION_SHUTDOWN, 4);
VALUE(FFSSW_MATCH_EXACT, 0);
VALUE(FFSSW_MATCH_IGNORE_CASE, 1);

#define TYPE(expr, type) _Static_assert(_Generic((expr), type: 1, default: 0), #expr)
#define MEMBER(type, field, member_type, offset) \
    VALUE(offsetof(type, field), offset); TYPE(((type *)0)->field, member_type)
TYPE((ffssw_status)0, int32_t);
TYPE((ffssw_entry_id)0, uint32_t);
TYPE((ffssw_scan_cancel)0, int (__cdecl *)(void *));
VALUE(sizeof(ffssw_volume_cursor), 24);
VALUE(_Alignof(ffssw_volume_cursor), 8);
MEMBER(ffssw_volume_cursor, volume_serial, uint64_t, 0);
MEMBER(ffssw_volume_cursor, journal_id, uint64_t, 8);
MEMBER(ffssw_volume_cursor, next_usn, int64_t, 16);
VALUE(sizeof(ffssw_generation), 48);
VALUE(_Alignof(ffssw_generation), 8);
MEMBER(ffssw_generation, cursor, ffssw_volume_cursor, 0);
MEMBER(ffssw_generation, skipped, uint64_t, 24);
MEMBER(ffssw_generation, generation, uint64_t, 32);
MEMBER(ffssw_generation, state, uint32_t, 40);

#define ABI_FUNCTION(name, result, ...) TYPE(&name, result (__cdecl *)(__VA_ARGS__));
#include "floor_exports.inc"
#undef ABI_FUNCTION
