#include "jz_fs.h"

#include "jz_memory.h"
#include "jz_system.h"
#include "jz_utf8.h"
#include "jz_value.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The host can load another fs.jz, so nothing here trusts its declarations */

static const char jz_fs_result[] = "result.Result";

static bool
jz_fs_fail(jz_script* script,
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
  return jz_new_enum(script, jz_id_of(type), jz_id_of("Failed"), result)
      && jz_new_string(message, length, &text)
      && jz_set_field(result, jz_id_of("message"), text);
}

/* Takes over the value */
static bool
jz_fs_succeed(jz_script* script,
              jz_value value,
              jz_value* result)
{
  if (!jz_new_enum(script, jz_id_of(jz_fs_result), jz_id_of("Ok"), result)) {
    jz_release(value);
    return false;
  }

  return jz_set_field(result, jz_id_of("value"), value);
}

/*
 * Returns 0 or an error code. The text ends with a zero that the length leaves
 * out. It can be there even after an error, so free it unless it is NULL.
 */
static int
jz_fs_load(const char* path, char** text, size_t* length)
{
  FILE* file = jz_system_open(path, "rb");
  if (!file) {
    return errno;
  }

  /* Some files, like the ones in /proc, don't know their size */
  int error = 0;
  size_t capacity = 0;
  while (!error && !feof(file)) {
    char* grown = jz_grow(*text, &capacity, *length + 4096, 1);
    if (!grown) {
      error = ENOMEM;
      break;
    }
    *text = grown;

    *length += fread(*text + *length, 1, capacity - *length - 1, file);
    (*text)[*length] = 0;
    if (ferror(file)) {
      error = errno;
    }
  }

  fclose(file);
  return error;
}

bool
jz_fs_normalize(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)script;
  (void)user;
  const char* path;
  size_t length;
  if (arg_count != 1 || !jz_get_string(args[0], &path, &length)) {
    return false;
  }

  char* copy = malloc(length + 1);
  if (!copy) {
    return false;
  }

  memcpy(copy, path, length + 1);
#ifdef _WIN32
  for (char* c = copy; (c = strchr(c, '\\')) != NULL;) {
    *c = '/';
  }
#endif

  bool ok = jz_new_string(copy, length, result);
  free(copy);
  return ok;
}

bool
jz_fs_read(jz_script* script,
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

  char* text = NULL;
  size_t length = 0;
  int error = jz_fs_load(path, &text, &length);
  bool ok;
  if (error) {
    ok = jz_fs_fail(script, jz_fs_result, "read", path, strerror(error), result);
  } else if (!jz_utf8_is_text(text, length)) {
    ok = jz_fs_fail(script, jz_fs_result, "read", path, "It isn't UTF-8 text", result);
  } else {
    jz_value string;
    ok = jz_new_string(text, length, &string)
      && jz_fs_succeed(script, string, result);
  }

  free(text);
  return ok;
}

static bool
jz_fs_finish(jz_script* script,
             const char* action,
             const char* path,
             int error,
             jz_value* result)
{
  static const char type[] = "fs.WriteResult";
  return error ? jz_fs_fail(script, type, action, path, strerror(error), result)
               : jz_new_enum(script, jz_id_of(type), jz_id_of("Ok"), result);
}

static bool
jz_fs_store(jz_script* script,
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

  return jz_fs_finish(script, "write", path, error, result);
}

bool
jz_fs_write(jz_script* script,
            const jz_value* args,
            size_t arg_count,
            jz_value* result,
            void* user)
{
  (void)user;
  return jz_fs_store(script, args, arg_count, "wb", result);
}

bool
jz_fs_append(jz_script* script,
             const jz_value* args,
             size_t arg_count,
             jz_value* result,
             void* user)
{
  (void)user;
  return jz_fs_store(script, args, arg_count, "ab", result);
}

bool
jz_fs_exists(jz_script* script,
             const jz_value* args,
             size_t arg_count,
             jz_value* result,
             void* user)
{
  (void)script;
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
jz_fs_remove(jz_script* script,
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
  return jz_fs_finish(script, "remove", path, error, result);
}

bool
jz_fs_rename(jz_script* script,
             const jz_value* args,
             size_t arg_count,
             jz_value* result,
             void* user)
{
  (void)user;
  const char* from;
  const char* to;
  if (arg_count != 2 || !jz_get_string(args[0], &from, NULL)
      || !jz_get_string(args[1], &to, NULL)) {
    return false;
  }

  int error = jz_system_rename(from, to) ? 0 : errno;
  return jz_fs_finish(script, "rename", from, error, result);
}

/* Both are paths without a slash at the end */
typedef struct
{
  const char* from;
  const char* to;
} jz_fs_copying;

static bool
jz_fs_copy_directory(const char* from, const char* to);

static bool
jz_fs_copy_entry(const char* name, bool is_directory, void* user)
{
  const jz_fs_copying* copying = user;
  size_t from_size = strlen(copying->from) + strlen(name) + 2;
  size_t to_size = strlen(copying->to) + strlen(name) + 2;
  char* from = malloc(from_size);
  char* to = malloc(to_size);
  bool ok = false;
  if (from && to) {
    snprintf(from, from_size, "%s/%s", copying->from, name);
    snprintf(to, to_size, "%s/%s", copying->to, name);
    ok = is_directory ? jz_fs_copy_directory(from, to)
                      : jz_system_copy_file(from, to);
  }

  int error = from && to ? errno : ENOMEM;
  free(from);
  free(to);
  errno = error;
  return ok;
}

static bool
jz_fs_copy_directory(const char* from, const char* to)
{
  jz_fs_copying copying = {from, to};
  return jz_system_create_directory(to)
      && jz_system_list(from, jz_fs_copy_entry, &copying);
}

/* Otherwise it would never end */
static bool
jz_fs_is_inside(const char* path, const char* directory)
{
  char a[4096];
  char b[4096];
  if (!jz_system_absolute(path, a, sizeof(a))
      || !jz_system_absolute(directory, b, sizeof(b))) {
    return false;
  }

  size_t length = strlen(b);
  return strncmp(a, b, length) == 0
      && (a[length] == 0 || a[length] == '/' || a[length] == '\\');
}

bool
jz_fs_copy(jz_script* script,
           const jz_value* args,
           size_t arg_count,
           jz_value* result,
           void* user)
{
  (void)user;
  const char* from;
  const char* to;
  if (arg_count != 2 || !jz_get_string(args[0], &from, NULL)
      || !jz_get_string(args[1], &to, NULL)) {
    return false;
  }

  bool ok;
  if (!jz_system_is_directory(from)) {
    ok = jz_system_copy_file(from, to);
  } else if (!jz_system_create_directory(to)) {
    ok = false;
  } else if (jz_fs_is_inside(to, from)) {
    ok = false;
    errno = EINVAL;
  } else {
    ok = jz_fs_copy_directory(from, to);
  }
  int error = ok ? 0 : errno;
  return jz_fs_finish(script, "copy", from, error, result);
}

typedef struct
{
  jz_script* script;
  jz_value entries;
} jz_fs_listing;

static bool
jz_fs_add_entry(const char* name, bool is_directory, void* user)
{
  size_t length = strlen(name);
  if (!jz_utf8_is_text(name, length)) {
    errno = EILSEQ;
    return false;
  }

  jz_fs_listing* listing = user;
  jz_value entry = jz_null();
  jz_value text;
  jz_value kind;
  bool ok = jz_new_struct(listing->script, jz_id_of("fs.Entry"), &entry)
         && jz_new_string(name, length, &text)
         && jz_set_field(&entry, jz_id_of("name"), text)
         && jz_new_enum(listing->script, jz_id_of("fs.EntryKind"),
                        jz_id_of(is_directory ? "Directory" : "File"), &kind)
         && jz_set_field(&entry, jz_id_of("kind"), kind);
  ok = jz_array_push(&listing->entries, entry) && ok;
  if (!ok) {
    errno = ENOMEM;
  }
  return ok;
}

static const char*
jz_fs_entry_name(const jz_value* entry)
{
  jz_value name;
  const char* text;
  return jz_get_field(*entry, jz_id_of("name"), &name)
          && jz_get_string(name, &text, NULL)
         ? text
         : "";
}

static int
jz_fs_compare(const void* a, const void* b)
{
  return strcmp(jz_fs_entry_name(a), jz_fs_entry_name(b));
}

bool
jz_fs_list(jz_script* script,
           const jz_value* args,
           size_t arg_count,
           jz_value* result,
           void* user)
{
  (void)user;
  const char* path;
  jz_fs_listing listing = {.script = script};
  if (arg_count != 1 || !jz_get_string(args[0], &path, NULL)
      || !jz_new_array(&listing.entries)) {
    return false;
  }

  if (!jz_system_list(path, jz_fs_add_entry, &listing)) {
    const char* reason = strerror(errno);
    jz_release(listing.entries);
    return jz_fs_fail(script, jz_fs_result, "list", path, reason, result);
  }

  /* Every system has its own order */
  jz_array_object* array = jz_value_array(listing.entries);
  if (array->count > 1) {
    qsort(array->items, array->count, sizeof(*array->items), jz_fs_compare);
  }
  return jz_fs_succeed(script, listing.entries, result);
}

bool
jz_fs_create_directory(jz_script* script,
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
  return jz_fs_finish(script, "create", path, error, result);
}
