#pragma once

#include "jz_api.h"
#include "jz_manifest.h"

/* Like "linux-x64", as in jazz.json */
extern const char jz_native_system[];

/*
 * Loads the library of a package, and builds it first if it has to. `cmake` is
 * where JazzConfig.cmake is, or NULL if the program doesn't build packages. Sets
 * the file of the manifest. The library is NULL if the package has none. Returns
 * false after reporting what is wrong.
 */
bool
jz_native_load(jz_manifest* manifest,
               const char* cmake,
               jz_arena* arena,
               jz_reporter* reporter,
               const jz_package_export** out);
