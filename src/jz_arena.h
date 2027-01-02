#pragma once

#include "jz.h"

#include <stddef.h>

typedef struct jz_arena_chunk jz_arena_chunk;

/* Zero-initialize before use */
typedef struct
{
  jz_arena_chunk* chunk;
} jz_arena;

typedef struct
{
  jz_arena_chunk* chunk;
  size_t used;
} jz_arena_mark;

void*
jz_arena_alloc(jz_arena* arena, size_t size);

jz_arena_mark
jz_arena_save(const jz_arena* arena);

/* Releases everything allocated since the mark was saved */
void
jz_arena_rewind(jz_arena* arena, jz_arena_mark mark);

JZ_API void
jz_arena_free(jz_arena* arena);
