#include "jz_memory.h"

#include <stdint.h>

#if JZ_DEBUG

#include <stddef.h>

#include "jz_list.h"
#include "jz_log.h"
#include "jz_mutex.h"
#include "jz_util.h"

typedef union
{
  struct
  {
    jz_list_entry link;
    const char* file;
    size_t line;
    size_t size;
  };
  jz_max_align align;
} jz_memory_header;

/* Shared by all threads */
static jz_list_head jz_memory_live_blocks;
static jz_mutex jz_memory_mutex = JZ_MUTEX_INIT;

static inline jz_memory_header*
jz_memory_header_of(void* ptr)
{
  return (jz_memory_header*)((char*)ptr - sizeof(jz_memory_header));
}

static inline void*
jz_memory_payload_of(jz_memory_header* header)
{
  return (char*)header + sizeof(jz_memory_header);
}

static inline int
jz_memory_block_size(size_t size, size_t* out)
{
  if (size <= SIZE_MAX - sizeof(jz_memory_header)) {
    *out = sizeof(jz_memory_header) + size;
    return 1;
  }

  return 0;
}

static inline void
jz_memory_link(jz_memory_header* header)
{
  jz_mutex_lock(&jz_memory_mutex);
  jz_list_add_tail(&jz_memory_live_blocks, &header->link);
  jz_mutex_unlock(&jz_memory_mutex);
}

static inline void
jz_memory_unlink(jz_memory_header* header)
{
  jz_mutex_lock(&jz_memory_mutex);
  jz_list_remove(&header->link);
  jz_mutex_unlock(&jz_memory_mutex);
}

static inline void
jz_memory_track(jz_memory_header* header,
                const char* file,
                size_t line,
                size_t size)
{
  header->file = file;
  header->line = line;
  header->size = size;
  jz_memory_link(header);
}

void*
jz_malloc_at(const char* file, size_t line, size_t size)
{
  size_t total;

  if (size == 0)
    size = 1;

  if (!jz_memory_block_size(size, &total))
    return NULL;

  jz_memory_header* header = (jz_memory_header*)malloc(total);
  if (!header)
    return NULL;

  jz_memory_track(header, file, line, size);
  return jz_memory_payload_of(header);
}

void*
jz_calloc_at(const char* file, size_t line, size_t count, size_t size)
{
  size_t total;

  if (count != 0 && size > SIZE_MAX / count)
    return NULL;

  size_t requested = count * size;
  if (requested == 0)
    requested = 1;

  if (!jz_memory_block_size(requested, &total))
    return NULL;

  jz_memory_header* header = (jz_memory_header*)calloc(1, total);
  if (!header)
    return NULL;

  jz_memory_track(header, file, line, requested);
  return jz_memory_payload_of(header);
}

void*
jz_realloc_at(const char* file, size_t line, void* ptr, size_t size)
{
  size_t total;

  if (!ptr)
    return jz_malloc_at(file, line, size);

  if (size == 0)
    size = 1;

  if (!jz_memory_block_size(size, &total))
    return NULL;

  jz_memory_header* header = jz_memory_header_of(ptr);
  jz_memory_unlink(header);

  jz_memory_header* resized = (jz_memory_header*)realloc(header, total);
  if (!resized) {
    jz_memory_link(header);
    return NULL;
  }

  jz_memory_track(resized, file, line, size);
  return jz_memory_payload_of(resized);
}

void*
jz_free_at(const char* file, size_t line, void* ptr)
{
  (void)file;
  (void)line;
  if (!ptr) {
    return NULL;
  }

  jz_memory_header* header = jz_memory_header_of(ptr);
  jz_memory_unlink(header);
  free(header);

  return NULL;
}

#endif

void*
jz_grow_at(const char* file,
           size_t line,
           void* items,
           size_t* capacity,
           size_t needed,
           size_t size)
{
  if (needed <= *capacity) {
    return items;
  }

  size_t count = *capacity ? *capacity * 2 : 4;
  count = count < needed ? needed : count;
  if (count > SIZE_MAX / size) {
    return NULL;
  }

  items = jz_realloc_at(file, line, items, count * size);
  *capacity = items ? count : *capacity;
  return items;
}

bool
jz_memory_init(void)
{
#if JZ_DEBUG
  jz_list_init(&jz_memory_live_blocks);
#endif
  return true;
}

void
jz_memory_shutdown(void)
{
  jz_memory_report();

#if JZ_DEBUG
  jz_list_entry* entry;
  jz_list_entry* safe;
  jz_mutex_lock(&jz_memory_mutex);
  jz_list_for_each_safe(entry, safe, &jz_memory_live_blocks) {
    jz_memory_header* header = jz_container_of(entry, jz_memory_header, link);
    jz_list_remove(&header->link);
    free(header);
  }
  jz_mutex_unlock(&jz_memory_mutex);
#endif
}

void
jz_memory_report(void)
{
#if JZ_DEBUG
  jz_list_entry* entry;
  jz_mutex_lock(&jz_memory_mutex);
  jz_list_for_each(entry, &jz_memory_live_blocks) {
    jz_memory_header* header = jz_container_of(entry, jz_memory_header, link);
    jz_log(JZ_LOG_ERR, "Memory leak: %zu bytes allocated at %s:%zu",
           header->size, jz_path_basename(header->file),
           header->line);
  }
  jz_mutex_unlock(&jz_memory_mutex);
#endif
}

