#pragma once

#include <stddef.h>
#include <string.h>

#if defined(_MSC_VER)
#define JZ_THREAD_LOCAL __declspec(thread)
#else
#define JZ_THREAD_LOCAL _Thread_local
#endif

/* Everything that malloc returns is aligned for this type */
#if defined(_MSC_VER) && !defined(__cplusplus)
typedef double jz_max_align; /* There is no max_align_t in C */
#else
typedef max_align_t jz_max_align;
#endif

#define jz_container_of(ptr, type, member)         \
  ((type*)((char*)(ptr) - offsetof(type, member)))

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

static inline const char*
jz_path_basename(const char* path)
{
  const char* p = strrchr(path, '/');
#if defined(_WIN32)
  const char* backslash = strrchr(path, '\\');
  if (backslash && (!p || backslash > p))
    p = backslash;
#endif
  return p ? p + 1 : path;
}
