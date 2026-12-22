#ifndef WINSEARCH_BUILD_PROBE_H
#define WINSEARCH_BUILD_PROBE_H

// Internal build fixture; this is not part of the public C API.
namespace winsearch { namespace detail {
int build_probe(bool fail) noexcept;
}}

#endif
