#pragma once

#include "jz.h"
#include "jz_arena.h"
#include "jz_bytecode.h"
#include "jz_manifest.h"
#include "jz_names.h"
#include "jz_parser.h"
#include "jz_report.h"
#include "jz_source.h"
#include "jz_token.h"

#include <stdbool.h>

/*
 * A namespace: all files that start with the same `package name;`. The files
 * without one share a package that has no name.
 */
typedef struct jz_package
{
  jz_name name;
  const jz_token* token;       /* Where the first file names it, or NULL */
  const jz_manifest* manifest; /* NULL if it isn't installed */
  struct jz_package* next;
} jz_package;

struct jz_module;

typedef struct jz_import
{
  const struct jz_module* module;
  jz_name name; /* What the file calls the package, see `import a as b;` */
  const struct jz_import* next;
} jz_import;

typedef struct jz_module_list
{
  const struct jz_module* module;
  const struct jz_module_list* next;
} jz_module_list;

/* A parsed file. The script itself has no name, and maybe no file */
typedef struct jz_module
{
  jz_name name;
  const char* file;
  const jz_manifest* manifest; /* The installed package it's from, or NULL */
  jz_token_array tokens;
  const jz_ast_node* root;
  const jz_package* package;
  const jz_import* imports;
  const jz_module_list* visible; /* With what imports have of their package */
  struct jz_module* next;
} jz_module;

/*
 * Parses the script and everything it imports, each file once. `import a.b;`
 * asks the loader for a/b.jz, no matter which file contains it, and then looks
 * for the installed package `a`. Files of a package do it the other way around.
 * Imported modules come before the ones that need them, the script is last.
 *
 * The modules live in the arena, but their names go to `names`, because errors
 * at runtime need them. Free the modules even when this fails.
 *
 * The file of the script is only for reports, can be NULL, and isn't copied.
 * `disk` is where it really is, if it's known. Without a loader, imports start in the directory, which ends with a slash or
 * is empty.
 *
 * All names in the files go to `known`, which points to their text.
 *
 * The manifests of the packages live in `names` too, and so does the list of
 * files, which can be NULL if nobody needs it.
 */
bool
jz_modules_load(jz_module** modules,
                jz_manifest** manifests,
                jz_program_file** files,
                jz_loader source_loader,
                const jz_directory* directories,
                jz_reporter* reporter,
                jz_arena* arena,
                jz_arena* names,
                jz_names* known,
                const char* directory,
                const char* file,
                const char* disk,
                const char* input);

/* Returns NULL when no module of the library has this name */
const char*
jz_module_library_name(jz_id name);

bool
jz_module_is_library(jz_id name);

void
jz_modules_free(jz_module* modules);
