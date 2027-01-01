#pragma once

#include "jz.h"
#include "jz_arena.h"

#include <stdbool.h>

typedef struct
{
  jz_loader_fn fn; /* NULL to read from the disk */
  void* user;
} jz_loader;

struct jz_source
{
  jz_arena* arena;
  const char* text; /* NULL until the loader finds it */
  const char* path; /* On the disk, or NULL if it isn't from there */
  bool is_import;
};

/*
 * For a path that isn't an import, so it starts in the working directory. The
 * text lives in the arena, and is NULL when there is no such file. `disk` can be
 * NULL, and gets the path where the loader found it, if it says so.
 */
const char*
jz_loader_read(jz_loader loader,
               jz_arena* arena,
               const char* path,
               const char** disk);
