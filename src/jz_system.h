#pragma once

#include <stdbool.h>
#include <stdio.h>

/* What the C library can't do on every system. Failures set errno */

FILE*
jz_system_open(const char* path, const char* mode);

/* Removes a file or an empty directory */
bool
jz_system_remove(const char* path);

/* Also succeeds when the directory is already there */
bool
jz_system_create_directory(const char* path);

/* Returns false to stop, and sets errno then */
typedef bool (*jz_system_entry_fn)(const char* name,
                                   bool is_directory,
                                   void* user);

/* In no particular order. Links count as what they point to */
bool
jz_system_list(const char* path, jz_system_entry_fn fn, void* user);
