#include "jz_arena.h"

#include "jz_memory.h"
#include "jz_util.h"

#include <stdint.h>

#define JZ_ARENA_CHUNK_SIZE ((size_t)64 * 1024)

struct jz_arena_chunk
{
  jz_arena_chunk* prev;
  size_t used;
  size_t capacity;
  jz_max_align data[];
};

void*
jz_arena_alloc(jz_arena* arena, size_t size)
{
  const size_t align = _Alignof(jz_max_align);
  if (size > SIZE_MAX - sizeof(jz_arena_chunk) - align) {
    return NULL;
  }

  size = (size + align - 1) & ~(align - 1);

  jz_arena_chunk* chunk = arena->chunk;
  if (!chunk || size > chunk->capacity - chunk->used) {
    size_t capacity = size > JZ_ARENA_CHUNK_SIZE ? size : JZ_ARENA_CHUNK_SIZE;
    chunk = jz_malloc(sizeof(*chunk) + capacity);
    if (!chunk) {
      return NULL;
    }

    chunk->prev = arena->chunk;
    chunk->used = 0;
    chunk->capacity = capacity;
    arena->chunk = chunk;
  }

  void* ptr = (char*)chunk->data + chunk->used;
  chunk->used += size;
  return ptr;
}

jz_arena_mark
jz_arena_save(const jz_arena* arena)
{
  return (jz_arena_mark){
    .chunk = arena->chunk,
    .used = arena->chunk ? arena->chunk->used : 0,
  };
}

void
jz_arena_rewind(jz_arena* arena, jz_arena_mark mark)
{
  while (arena->chunk != mark.chunk) {
    jz_arena_chunk* prev = arena->chunk->prev;
    jz_free(arena->chunk);
    arena->chunk = prev;
  }

  if (arena->chunk) {
    arena->chunk->used = mark.used;
  }
}

void
jz_arena_free(jz_arena* arena)
{
  jz_arena_rewind(arena, (jz_arena_mark){0});
}
