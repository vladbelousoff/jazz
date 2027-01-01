#pragma once

#include "jz.h"
#include "jz_manifest.h"

/* Like "linux-x64", as in jazz.json */
const char*
jz_native_system(void);

typedef bool (*jz_package_init_fn)(jz_vm* vm);

/*
 * Loads the library of a package, and builds it first if it has to. `include`
 * is where JazzConfig.cmake is, or NULL if the program doesn't build packages. Sets
 * the file of the manifest. The function is NULL if the package has no library. Returns
 * false after reporting what is wrong.
 */
bool
jz_native_load(jz_manifest* manifest,
               const char* include,
               jz_arena* arena,
               jz_reporter* reporter,
               jz_package_init_fn* out);
