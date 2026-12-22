#ifndef FFSSW_BUILD_PROBE_H
#define FFSSW_BUILD_PROBE_H

// Internal build fixture; this is not part of the public C API.
namespace ffssw { namespace detail {
int build_probe(bool fail) noexcept;
}}

#endif
