#include "jz_files.h"

#include "jz_memory.h"
#include "jz_system.h"
#include "jz_utf8.h"
#include "jz_value.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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

/* Takes over the value */
static bool
jz_files_succeed(jz_vm* vm,
                 const char* type,
                 const char* field,
                 jz_value value,
                 jz_value* result)
{
  if (!jz_new_enum(vm, jz_id_of(type), jz_id_of("Ok"), result)) {
    jz_release(value);
    return false;
  }

  return jz_set_field(result, jz_id_of(field), value);
}

/*
 * Returns 0 or an error code. The text ends with a zero that the length leaves
 * out. It can be there even after an error, so free it unless it is NULL.
 */
static int
jz_files_load(const char* path, char** text, size_t* length)
{
  FILE* file = jz_system_open(path, "rb");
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
    ok = jz_new_string(text, length, &string)
      && jz_files_succeed(vm, type, "text", string, result);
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

  FILE* file = jz_system_open(path, mode);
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
  FILE* file = jz_system_open(path, "rb");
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

  int error = jz_system_remove(path) ? 0 : errno;
  return jz_files_finish(vm, "remove", path, error, result);
}

typedef struct
{
  jz_vm* vm;
  jz_value entries;
} jz_files_listing;

static bool
jz_files_add_entry(const char* name, bool is_directory, void* user)
{
  size_t length = strlen(name);
  if (!jz_files_is_text(name, length)) {
    errno = EILSEQ;
    return false;
  }

  jz_files_listing* listing = user;
  jz_value entry = jz_null();
  jz_value text;
  bool ok = jz_new_struct(listing->vm, jz_id_of("files.Entry"), &entry)
         && jz_new_string(name, length, &text)
         && jz_set_field(&entry, jz_id_of("name"), text)
         && jz_set_field(&entry, jz_id_of("isDirectory"),
                         jz_bool(is_directory));
  ok = jz_array_push(&listing->entries, entry) && ok;
  if (!ok) {
    errno = ENOMEM;
  }
  return ok;
}

static const char*
jz_files_entry_name(const jz_value* entry)
{
  jz_value name;
  const char* text;
  return jz_get_field(*entry, jz_id_of("name"), &name)
          && jz_get_string(name, &text, NULL)
         ? text
         : "";
}

static int
jz_files_compare(const void* a, const void* b)
{
  return strcmp(jz_files_entry_name(a), jz_files_entry_name(b));
}

bool
jz_files_list(jz_vm* vm,
              const jz_value* args,
              size_t arg_count,
              jz_value* result,
              void* user)
{
  (void)user;
  static const char type[] = "files.ListResult";
  const char* path;
  jz_files_listing listing = {.vm = vm};
  if (arg_count != 1 || !jz_get_string(args[0], &path, NULL)
      || !jz_new_array(&listing.entries)) {
    return false;
  }

  if (!jz_system_list(path, jz_files_add_entry, &listing)) {
    const char* reason = strerror(errno);
    jz_release(listing.entries);
    return jz_files_fail(vm, type, "list", path, reason, result);
  }

  /* Every system has its own order */
  jz_array_object* array = jz_value_array(listing.entries);
  if (array->count > 1) {
    qsort(array->items, array->count, sizeof(*array->items), jz_files_compare);
  }
  return jz_files_succeed(vm, type, "entries", listing.entries, result);
}

bool
jz_files_create_directory(jz_vm* vm,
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

  int error = jz_system_create_directory(path) ? 0 : errno;
  return jz_files_finish(vm, "create", path, error, result);
}
