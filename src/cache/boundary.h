#pragma once
#include "libffssw.h"
#include <new>
#include <stdexcept>

namespace ffssw::cache {
// Path and checkpoint size validation uses length_error at these ABI edges.
template<class F> ffssw_status boundary(F &&operation) noexcept {
    try { return operation(); }
    catch (const std::length_error &) { return FFSSW_INVALID_ARGUMENT; }
    catch (const std::bad_alloc &) { return FFSSW_OUT_OF_MEMORY; }
    catch (...) { return FFSSW_INTERNAL_ERROR; }
}
} // namespace ffssw::cache
