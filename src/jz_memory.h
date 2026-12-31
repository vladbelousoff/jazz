#pragma once

#define jz_malloc(size)        jz_malloc_at(__FILE__, __LINE__, (size))
#define jz_calloc(count, size) jz_calloc_at(__FILE__, __LINE__, (count), (size))
#define jz_realloc(ptr, size)  jz_realloc_at(__FILE__, __LINE__, (ptr), (size))
#define jz_free(ptr)           jz_free_at(__FILE__, __LINE__, (ptr))

/*
 * Makes room for at least `needed` items, twice as many as before if it has to
 * move them. Returns NULL without enough memory, and changes nothing then.
 */
#define jz_grow(items, capacity, needed, size)                          \
  jz_grow_at(__FILE__, __LINE__, (items), (capacity), (needed), (size))

#include <stdbool.h>
#include <stdlib.h>

#if JZ_DEBUG

void*
jz_malloc_at(const char* file, size_t line, size_t size);

void*
jz_calloc_at(const char* file, size_t line, size_t count, size_t size);

void*
jz_realloc_at(const char* file, size_t line, void* ptr, size_t size);

void*
jz_free_at(const char* file, size_t line, void* ptr);

#else

static inline void*
jz_malloc_at(const char* file, size_t line, size_t size)
{
  (void)file;
  (void)line;
  return malloc(size);
}

static inline void*
jz_calloc_at(const char* file, size_t line, size_t count, size_t size)
{
  (void)file;
  (void)line;
  return calloc(count, size);
}

static inline void*
jz_realloc_at(const char* file, size_t line, void* ptr, size_t size)
{
  (void)file;
  (void)line;
  return realloc(ptr, size);
}

static inline void*
jz_free_at(const char* file, size_t line, void* ptr)
{
  (void)file;
  (void)line;
  free(ptr);
  return NULL;
}

#endif

void*
jz_grow_at(const char* file,
           size_t line,
           void* items,
           size_t* capacity,
           size_t needed,
           size_t size);

bool
jz_memory_init(void);

void
jz_memory_shutdown(void);

void
jz_memory_report(void);
