#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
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
 * of the line out. It is NULL when there are no more lines. The caller frees it.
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

/* The time of the last change only makes sense next to another one */
bool
jz_system_stat(const char* path, uint64_t* size, uint64_t* time);

/* Replaces an existing file */
bool
jz_system_rename(const char* from, const char* to);

/* The same path from the root on. Returns false if the buffer is too small */
bool
jz_system_absolute(const char* path, char* buffer, size_t size);

/* Where programs keep what they can make again. Returns false without one */
bool
jz_system_cache_directory(char* buffer, size_t size);

/*
 * Waits until no other process has the lock on this file, which stays there.
 * Returns -1 after an error.
 */
intptr_t
jz_system_lock(const char* path);

void
jz_system_unlock(intptr_t lock);

/*
 * Runs a program without a shell, and waits for it. The arguments start with
 * its name and end with NULL, and what it prints goes to the file. Returns its
 * exit code, or -1 after an error, which is ENOENT if there is no such program.
 */
int
jz_system_run(const char* const* args, const char* output);

typedef void (*jz_system_fn)(void);

/*
 * Loads a dynamic library, which stays loaded until the process ends, and finds
 * a function in it. Only when it can't be loaded, the message says why.
 */
jz_system_fn
jz_system_load(const char* path, const char* symbol, char* message, size_t size);
