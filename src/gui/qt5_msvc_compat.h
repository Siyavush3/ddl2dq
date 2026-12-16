// SPDX-License-Identifier: MIT
// Qt 5.15 headers call stdext::make_checked_array_iterator and
// stdext::make_unchecked_array_iterator. Newer MSVC versions removed them, so
// these plain-pointer versions are given here. Where the old ones still exist,
// these are more specialized and are chosen instead (no deprecation warnings).
// The file is included first in every source of the app, only for MSVC with Qt 5.
#pragma once

#if defined(_MSC_VER) && !defined(__clang__)
#include <cstddef>

namespace stdext {
template <class T>
inline T* make_unchecked_array_iterator(T* p) {
    return p;
}
template <class T>
inline T* make_checked_array_iterator(T* p, std::size_t) {
    return p;
}
}  // namespace stdext
#endif
