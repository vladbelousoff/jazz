#pragma once

#include <stddef.h>

/*
 * jz_countof(arr) - number of elements in a static array.
 *
 * On GCC/Clang passing a pointer instead of an array is a compile-time
 * error. In C++ a constexpr template gives the same guarantee. Other
 * compilers (e.g. MSVC in C mode) fall back to the plain sizeof division.
 */
#if defined(__cplusplus)

template<typename T, size_t N> constexpr size_t
jz__countof(T (&)[N]) noexcept
{
  return N;
}

#define jz_countof(arr) jz__countof(arr)

#elif defined(__GNUC__) || defined(__clang__)

#define jz__is_array(arr)                                \
  (!__builtin_types_compatible_p(__typeof__(arr),        \
                                 __typeof__(&(arr)[0])))

#define jz__must_be_array(arr)                                      \
  (0 * sizeof(struct {                                              \
     _Static_assert(jz__is_array(arr), "jz_countof: not an array"); \
     int jz__unused;                                                \
   }))

#define jz_countof(arr)                                     \
  (sizeof(arr) / sizeof((arr)[0]) + jz__must_be_array(arr))

#else

#define jz_countof(arr) (sizeof(arr) / sizeof((arr)[0]))

#endif
