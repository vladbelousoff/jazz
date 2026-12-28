#pragma once

#include "jz_arena.h"
#include "jz_parser.h"
#include "jz_token.h"

#include <stdbool.h>

/* A parsed file. The script itself has no name and no file */
typedef struct jz_module
{
  const char* name;
  const char* file;
  jz_token_array tokens;
  const jz_ast_node* root;
  struct jz_module* next;
} jz_module;

/*
 * Parses the script and everything it imports, each file once. `import a.b`
 * reads a/b.jz from the working directory, no matter which file contains it.
 * Imported modules come before the ones that need them, the script is last.
 *
 * The modules live in the arena, but their names go to `names`, because errors
 * at runtime need them. Free the modules even when this fails.
 */
bool
jz_modules_load(jz_module** modules,
                jz_arena* arena,
                jz_arena* names,
                const char* input);

void
jz_modules_free(jz_module* modules);
