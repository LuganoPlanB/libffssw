#include "libffssw.h"

extern "C" const char *ffssw_get_version(void) {
    return FFSSW_BUILD_VERSION;
}

extern "C" const char *ffssw_status_string(ffssw_status status) {
    switch (status) {
    case FFSSW_OK: return "FFSSW_OK";
    case FFSSW_INVALID_ARGUMENT: return "FFSSW_INVALID_ARGUMENT";
    case FFSSW_OUT_OF_MEMORY: return "FFSSW_OUT_OF_MEMORY";
    case FFSSW_INTERNAL_ERROR: return "FFSSW_INTERNAL_ERROR";
    case FFSSW_BUFFER_TOO_SMALL: return "FFSSW_BUFFER_TOO_SMALL";
    case FFSSW_CANCELLED: return "FFSSW_CANCELLED";
    case FFSSW_IO_ERROR: return "FFSSW_IO_ERROR";
    case FFSSW_PARTIAL: return "FFSSW_PARTIAL";
    case FFSSW_UNSUPPORTED: return "FFSSW_UNSUPPORTED";
    case FFSSW_ACCESS_DENIED: return "FFSSW_ACCESS_DENIED";
    case FFSSW_STALE: return "FFSSW_STALE";
    case FFSSW_REBUILD_REQUIRED: return "FFSSW_REBUILD_REQUIRED";
    case FFSSW_SHUTDOWN: return "FFSSW_SHUTDOWN";
    default: return "FFSSW_UNKNOWN_STATUS";
    }
}
