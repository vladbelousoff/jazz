#pragma once

#define jz_malloc(size)        jz_malloc_at(__FILE__, __LINE__, (size))
#define jz_calloc(count, size) jz_calloc_at(__FILE__, __LINE__, (count), (size))
#define jz_resize(ptr, size)   jz_resize_at(__FILE__, __LINE__, (ptr), (size))
#define jz_delete(ptr)         jz_delete_at(__FILE__, __LINE__, (ptr))

#include <stdlib.h>

#if JZ_DEBUG

void*
jz_malloc_at(const char* file, size_t line, size_t size);

void*
jz_calloc_at(const char* file, size_t line, size_t count, size_t size);

void*
jz_resize_at(const char* file, size_t line, void* ptr, size_t size);

void*
jz_delete_at(const char* file, size_t line, void* ptr);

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
jz_resize_at(const char* file, size_t line, void* ptr, size_t size)
{
  (void)file;
  (void)line;
  return realloc(ptr, size);
}

static inline void*
jz_delete_at(const char* file, size_t line, void* ptr)
{
  (void)file;
  (void)line;
  free(ptr);
  return NULL;
}

#endif

int
jz_memory_init(void);

void
jz_memory_free(void);

void
jz_memory_report(void);

