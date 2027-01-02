#pragma once

#include "jz.h"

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

bool
jz_system_is_directory(const char* path);

/* The time of the last change only makes sense next to another one */
JZ_API bool
jz_system_stat(const char* path, uint64_t* size, uint64_t* time);

/* Replaces an existing file */
bool
jz_system_rename(const char* from, const char* to);

/* Replaces an existing file too, and keeps the time of the last change */
bool
jz_system_copy_file(const char* from, const char* to);

/* Is gone once it is closed. Returns NULL after an error */
FILE*
jz_system_open_temporary(void);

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

/* Gets NAME=value, and returns false to stop */
typedef bool (*jz_system_variable_fn)(const char* variable, void* user);

/* The environment variables of this process */
bool
jz_system_list_variables(jz_system_variable_fn fn, void* user);

typedef struct
{
  const char* const* args;        /* The program comes first, and NULL last */
  const char* directory;          /* NULL for the one of this process */
  const char* const* environment; /* NAME=value to change, then NULL. Or NULL */
  FILE* input;                    /* NULL if there is none */
  FILE* output;
  FILE* errors;
} jz_system_command;

/*
 * Runs a program without a shell, and waits for it. Without a slash, it has to
 * be in PATH. Sets the exit code, or returns false if it can't start. Then errno
 * is ENOENT if there is no such program.
 */
bool
jz_system_run(const jz_system_command* command, int* code);

typedef void (*jz_system_fn)(void);

/*
 * Loads a dynamic library, which stays loaded until the process ends, and finds
 * a function in it. Only when it can't be loaded, the message says why.
 */
jz_system_fn
jz_system_load(const char* path, const char* symbol, char* message, size_t size);
