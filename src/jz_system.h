#pragma once

#include <stdbool.h>
#include <stdio.h>

/*
 * What the C library can't do on every system. Failures set errno, unless the
 * function returns the error code itself
 */

FILE*
jz_system_open(const char* path, const char* mode);

/*
 * Reads a line from stdin, as UTF-8 if it comes from a console. Returns 0 or an
 * error code. The text ends with a zero, and the length leaves that and the end
 * of the line out. It is NULL when there are no more lines. Free it with
 * jz_free.
 */
int
jz_system_read_line(char** text, size_t* length);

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
