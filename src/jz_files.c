#include "jz_files.h"

#include "jz_memory.h"
#include "jz_utf8.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The host can load another files.jz, so nothing here trusts its declarations */

static bool
jz_files_fail(jz_vm* vm,
              const char* type,
              const char* action,
              const char* path,
              const char* reason,
              jz_value* result)
{
  char message[1024];
  size_t length = jz_utf8_format(message, sizeof(message), "Can't %s %s: %s",
                                 action, path, reason);
  jz_value text;
  return jz_new_enum(vm, jz_id_of(type), jz_id_of("Failed"), result)
      && jz_new_string(message, length, &text)
      && jz_set_field(result, jz_id_of("message"), text);
}

/*
 * Returns 0 or an error code. The text ends with a zero that the length leaves
 * out. It can be there even after an error, so free it unless it is NULL.
 */
static int
jz_files_load(const char* path, char** text, size_t* length)
{
  FILE* file = fopen(path, "rb");
  if (!file) {
    return errno;
  }

  /* Some files, like the ones in /proc, don't know their size */
  int error = 0;
  size_t capacity = 0;
  while (!error && !feof(file)) {
    if (*length + 1 >= capacity) {
      size_t doubled = capacity ? capacity * 2 : 4096;
      char* grown = doubled > capacity ? jz_realloc(*text, doubled) : NULL;
      if (!grown) {
        error = ENOMEM;
        break;
      }
      *text = grown;
      capacity = doubled;
    }

    *length += fread(*text + *length, 1, capacity - *length - 1, file);
    (*text)[*length] = 0;
    if (ferror(file)) {
      error = errno;
    }
  }

  fclose(file);
  return error;
}

/* The decoder stops at a zero, so this also rejects one inside the text */
static bool
jz_files_is_text(const char* text, size_t length)
{
  size_t i = 0;
  uint32_t c;
  for (size_t size; i < length; i += size) {
    size = jz_utf8_decode(text + i, &c);
    if (!size) {
      return false;
    }
  }

  return true;
}

bool
jz_files_read(jz_vm* vm,
              const jz_value* args,
              size_t arg_count,
              jz_value* result,
              void* user)
{
  (void)user;
  static const char type[] = "files.ReadResult";
  const char* path;
  if (arg_count != 1 || !jz_get_string(args[0], &path, NULL)) {
    return false;
  }

  char* text = NULL;
  size_t length = 0;
  int error = jz_files_load(path, &text, &length);
  bool ok;
  if (error) {
    ok = jz_files_fail(vm, type, "read", path, strerror(error), result);
  } else if (!jz_files_is_text(text, length)) {
    ok = jz_files_fail(vm, type, "read", path, "It isn't UTF-8 text", result);
  } else {
    jz_value string;
    ok = jz_new_enum(vm, jz_id_of(type), jz_id_of("Ok"), result)
      && jz_new_string(text, length, &string)
      && jz_set_field(result, jz_id_of("text"), string);
  }

  if (text) {
    jz_free(text);
  }
  return ok;
}

static bool
jz_files_finish(jz_vm* vm,
                const char* action,
                const char* path,
                int error,
                jz_value* result)
{
  static const char type[] = "files.Result";
  return error ? jz_files_fail(vm, type, action, path, strerror(error), result)
               : jz_new_enum(vm, jz_id_of(type), jz_id_of("Ok"), result);
}

static bool
jz_files_store(jz_vm* vm,
               const jz_value* args,
               size_t arg_count,
               const char* mode,
               jz_value* result)
{
  const char* path;
  const char* text;
  size_t length;
  if (arg_count != 2 || !jz_get_string(args[0], &path, NULL)
      || !jz_get_string(args[1], &text, &length)) {
    return false;
  }

  FILE* file = fopen(path, mode);
  int error = file ? 0 : errno;
  if (file) {
    if (fwrite(text, 1, length, file) != length) {
      error = errno;
    }
    /* A full disk may only show up here */
    if (fclose(file) != 0 && !error) {
      error = errno;
    }
  }

  return jz_files_finish(vm, "write", path, error, result);
}

bool
jz_files_write(jz_vm* vm,
               const jz_value* args,
               size_t arg_count,
               jz_value* result,
               void* user)
{
  (void)user;
  return jz_files_store(vm, args, arg_count, "wb", result);
}

bool
jz_files_append(jz_vm* vm,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)user;
  return jz_files_store(vm, args, arg_count, "ab", result);
}

bool
jz_files_exists(jz_vm* vm,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)vm;
  (void)user;
  const char* path;
  if (arg_count != 1 || !jz_get_string(args[0], &path, NULL)) {
    return false;
  }

  /* Some systems open directories too, but can't read them */
  FILE* file = fopen(path, "rb");
  bool found = file && (fgetc(file) != EOF || !ferror(file));
  if (file) {
    fclose(file);
  }

  *result = jz_bool(found);
  return true;
}

bool
jz_files_remove(jz_vm* vm,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)user;
  const char* path;
  if (arg_count != 1 || !jz_get_string(args[0], &path, NULL)) {
    return false;
  }

  int error = remove(path) == 0 ? 0 : errno;
  return jz_files_finish(vm, "remove", path, error, result);
}
