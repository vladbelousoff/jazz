#pragma once

#include "jz.h"
#include "jz_arena.h"
#include "jz_names.h"
#include "jz_parser.h"
#include "jz_report.h"
#include "jz_token.h"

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
  bool is_import;
};

/*
 * For a path that isn't an import, so it starts in the working directory. The
 * text lives in the arena, and is NULL when there is no such file.
 */
const char*
jz_loader_read(jz_loader loader, jz_arena* arena, const char* path);

/*
 * A namespace: all files that start with the same `package name;`. The files
 * without one share a package that has no name.
 */
typedef struct jz_package
{
  jz_name name;
  struct jz_package* next;
} jz_package;

struct jz_module;

typedef struct jz_import
{
  const struct jz_module* module;
  jz_name name; /* What the file calls the package, see `import a as b;` */
  const struct jz_import* next;
} jz_import;

/* A parsed file. The script itself has no name, and maybe no file */
typedef struct jz_module
{
  jz_name name;
  const char* file;
  jz_token_array tokens;
  const jz_ast_node* root;
  const jz_package* package;
  const jz_import* imports;
  struct jz_module* next;
} jz_module;

/*
 * Parses the script and everything it imports, each file once. `import a.b;`
 * asks the loader for a/b.jz, no matter which file contains it.
 * Imported modules come before the ones that need them, the script is last.
 *
 * The modules live in the arena, but their names go to `names`, because errors
 * at runtime need them. Free the modules even when this fails.
 *
 * The file of the script is only for reports, can be NULL, and isn't copied.
 * Without a loader, imports start in the directory, which ends with a slash or
 * is empty.
 *
 * All names in the files go to `known`, which points to their text.
 */
bool
jz_modules_load(jz_module** modules,
                jz_loader source_loader,
                jz_reporter* reporter,
                jz_arena* arena,
                jz_arena* names,
                jz_names* known,
                const char* directory,
                const char* file,
                const char* input);

/* Returns NULL when no module of the library has this name */
const char*
jz_module_library_name(jz_id name);

bool
jz_module_is_library(jz_id name);

void
jz_modules_free(jz_module* modules);
