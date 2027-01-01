#include "jz_native.h"

#include "jz_mutex.h"
#include "jz_system.h"
#include "jz_utf8.h"
#include "jz_util.h"
#include "jz_vm.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#define JZ_NATIVE_OS        "windows"
#define JZ_NATIVE_EXTENSION ".dll"
#elif defined(__APPLE__)
#define JZ_NATIVE_OS        "macos"
#define JZ_NATIVE_EXTENSION ".dylib"
#elif defined(__linux__)
#define JZ_NATIVE_OS        "linux"
#define JZ_NATIVE_EXTENSION ".so"
#else
#define JZ_NATIVE_OS        "other"
#define JZ_NATIVE_EXTENSION ".so"
#endif

#if defined(__x86_64__) || defined(_M_X64)
#define JZ_NATIVE_CPU "x64"
#elif defined(__aarch64__) || defined(_M_ARM64)
#define JZ_NATIVE_CPU "arm64"
#else
#define JZ_NATIVE_CPU "other"
#endif

#define JZ_NATIVE_PATH_MAX  4096
#define JZ_NATIVE_DEPTH_MAX 16

const char jz_native_system[] = JZ_NATIVE_OS "-" JZ_NATIVE_CPU;

static jz_mutex jz_native_mutex = JZ_MUTEX_INIT;

/* What a library calls instead of the functions with these names */

static void
jz_native_script_error(jz_script* script, const char* message)
{
  jz_script_error(script, "%s", message);
}

static const jz_api jz_native_api = {
  .jz_package_error = jz_vm_package_error,
  .jz_script_error = jz_native_script_error,
  .jz_vm_register = jz_vm_register_package,
  .jz_script_retain = jz_script_retain,
  .jz_script_release = jz_script_release,
  .jz_script_find = jz_script_find,
  .jz_call = jz_call,
  .jz_script_type_arg = jz_script_type_arg,
  .jz_script_has_type = jz_script_has_type,
  .jz_null = jz_null,
  .jz_bool = jz_bool,
  .jz_int = jz_int,
  .jz_float = jz_float,
  .jz_new_string = jz_new_string,
  .jz_new_array = jz_new_array,
  .jz_new_dict = jz_new_dict,
  .jz_new_struct = jz_new_struct,
  .jz_new_enum = jz_new_enum,
  .jz_new_handle = jz_new_handle,
  .jz_new_shared_handle = jz_new_shared_handle,
  .jz_array_push = jz_array_push,
  .jz_dict_put = jz_dict_put,
  .jz_set_field = jz_set_field,
  .jz_get_kind = jz_get_kind,
  .jz_is_null = jz_is_null,
  .jz_get_type = jz_get_type,
  .jz_get_bool = jz_get_bool,
  .jz_get_int = jz_get_int,
  .jz_get_float = jz_get_float,
  .jz_get_string = jz_get_string,
  .jz_get_handle = jz_get_handle,
  .jz_get_handle_owner = jz_get_handle_owner,
  .jz_get_enum = jz_get_enum,
  .jz_get_member = jz_get_member,
  .jz_get_field = jz_get_field,
  .jz_get_field_at = jz_get_field_at,
  .jz_get_count = jz_get_count,
  .jz_get_item = jz_get_item,
  .jz_get_entry = jz_get_entry,
  .jz_get_entry_at = jz_get_entry_at,
  .jz_retain = jz_retain,
  .jz_release = jz_release,
};

/* Building */

typedef struct
{
  const jz_manifest* manifest;
  jz_reporter* reporter;
  char directory[JZ_NATIVE_PATH_MAX]; /* In the package */
  char built[JZ_NATIVE_PATH_MAX];     /* What CMake makes */
  char file[JZ_NATIVE_PATH_MAX];      /* What it is renamed to */
  char log[JZ_NATIVE_PATH_MAX];
} jz_native_build;

typedef struct
{
  const char* path;
  size_t root; /* Length of the part that depends on where the script started */
  size_t depth;
  uint64_t stamp;
} jz_native_scan;

static bool
jz_native_join(char* buffer, const char* directory, const char* name)
{
  return (size_t)snprintf(buffer, JZ_NATIVE_PATH_MAX, "%s/%s", directory, name)
       < JZ_NATIVE_PATH_MAX;
}

static bool
jz_native_ends_with(const char* text, const char* end)
{
  size_t length = strlen(text);
  size_t end_length = strlen(end);
  return length >= end_length
      && strcmp(text + length - end_length, end) == 0;
}

static bool
jz_native_scan_entry(const char* name, bool is_directory, void* user)
{
  jz_native_scan* scan = user;
  char path[JZ_NATIVE_PATH_MAX];
  bool is_build =
    scan->depth == 0 && is_directory && strcmp(name, "build") == 0;
  if (name[0] == '.' || is_build || jz_native_ends_with(name, ".jz")
      || strcmp(name, "jazz.json") == 0
      || !jz_native_join(path, scan->path, name)) {
    return true;
  }

  if (is_directory) {
    jz_native_scan inner = {
      .path = path,
      .root = scan->root,
      .depth = scan->depth + 1,
    };
    if (inner.depth < JZ_NATIVE_DEPTH_MAX) {
      jz_system_list(path, jz_native_scan_entry, &inner);
      scan->stamp += inner.stamp;
    }
    return true;
  }

  /* The entries have no order, so this can't depend on it either */
  uint64_t values[3] = {jz_id_of(path + scan->root)};
  if (jz_system_stat(path, &values[1], &values[2])) {
    scan->stamp += jz_id_of_text((const char*)values, sizeof(values));
  }
  return true;
}

/* Changes with every file that the library could be made of */
static uint64_t
jz_native_stamp(const jz_manifest* manifest, const char* cmake)
{
  char include[JZ_NATIVE_PATH_MAX];
  const char* const directories[] = {manifest->directory, cmake, include};
  uint64_t stamp = 0;
  for (size_t i = 0; i < jz_countof(directories); ++i) {
    if (directories[i] == include
        && !jz_native_join(include, cmake, "../include")) {
      continue;
    }
    jz_native_scan scan = {
      .path = directories[i],
      .root = strlen(directories[i]),
    };
    jz_system_list(scan.path, jz_native_scan_entry, &scan);
    stamp += scan.stamp;
  }

  return stamp;
}

static void
jz_native_build_fail(const jz_native_build* build, const char* reason)
{
  jz_report_mistake(build->reporter, NULL, 0, 0,
                    "Can't build the package `%s`: %s",
                    build->manifest->name.text, reason);
}

static bool
jz_native_contains(const char* line, const char* word)
{
  size_t length = strlen(word);
  for (; *line; ++line) {
    size_t i = 0;
    while (i < length && tolower((unsigned char)line[i]) == word[i]) {
      ++i;
    }
    if (i == length) {
      return true;
    }
  }

  return false;
}

/* Removes spaces around a line, and returns its start */
static char*
jz_native_trim(char* line)
{
  size_t length = strlen(line);
  while (length > 0 && isspace((unsigned char)line[length - 1])) {
    line[--length] = 0;
  }
  while (isspace((unsigned char)*line)) {
    ++line;
  }
  return line;
}

/* Reports the first error in the log. The rest is often caused by it */
static void
jz_native_report_log(const jz_native_build* build)
{
  char line[512];
  char found[512] = "CMake failed";
  bool has_error = false;
  FILE* log = jz_system_open(build->log, "rb");
  while (log && fgets(line, sizeof(line), log)) {
    const char* text = jz_native_trim(line);
    if (has_error && *text) {
      /* The reason of CMake is on the next line */
      size_t length = strlen(found);
      jz_utf8_format(found + length, sizeof(found) - length, " %s", text);
      break;
    }
    if (!has_error
        && (jz_native_contains(text, "error:")
            || jz_native_contains(text, "error at ")
            || jz_native_contains(text, ": error "))) {
      jz_utf8_format(found, sizeof(found), "%s", text);
      has_error = true;
      if (!jz_native_contains(text, "cmake error")) {
        break;
      }
    }
  }
  if (log) {
    fclose(log);
  }

  char reason[1024];
  jz_utf8_format(reason, sizeof(reason), "%.300s\nAll of it is in %s", found,
                 build->log);
  jz_native_build_fail(build, reason);
}

/* Returns false after an error, or sets whether the program succeeded */
static bool
jz_native_run(const jz_native_build* build, const char* const* args, bool* ok)
{
  int code = jz_system_run(args, build->log);
  if (code < 0) {
    jz_native_build_fail(build, errno == ENOENT
                                  ? "It needs CMake, which isn't installed"
                                  : strerror(errno));
  }
  *ok = code == 0;
  return code >= 0;
}

static bool
jz_native_configure(const jz_native_build* build, const char* cmake)
{
  char jazz[JZ_NATIVE_PATH_MAX + 16];
  snprintf(jazz, sizeof(jazz), "-DJazz_DIR=%s", cmake);
  const char* const args[] = {
    "cmake",
    "-S",
    build->manifest->directory,
    "-B",
    build->directory,
    "-DCMAKE_BUILD_TYPE=Release",
    jazz,
    NULL,
  };
  bool ok;
  if (!jz_native_run(build, args, &ok)) {
    return false;
  }

  /* CMake refuses what it made before the package was moved */
  char cache[JZ_NATIVE_PATH_MAX];
  if (!ok && jz_native_join(cache, build->directory, "CMakeCache.txt")
      && jz_system_remove(cache) && !jz_native_run(build, args, &ok)) {
    return false;
  }
  if (!ok) {
    jz_native_report_log(build);
  }
  return ok;
}

static bool
jz_native_compile(const jz_native_build* build)
{
  const char* const args[] = {
    "cmake",
    "--build",
    build->directory,
    "--config",
    "Release",
    NULL,
  };
  bool ok;
  if (!jz_native_run(build, args, &ok)) {
    return false;
  }
  if (!ok) {
    jz_native_report_log(build);
    return false;
  }

  if (!jz_system_rename(build->built, build->file)) {
    char reason[JZ_NATIVE_PATH_MAX];
    jz_utf8_format(reason, sizeof(reason),
                   "Its CMakeLists.txt needs `jz_add_package(%s ...)`",
                   build->manifest->name.text);
    jz_native_build_fail(build, reason);
    return false;
  }
  return true;
}

/* Removes what was built for an older version of the source code */
static bool
jz_native_clean_entry(const char* name, bool is_directory, void* user)
{
  const jz_native_build* build = user;
  const char* package = build->manifest->name.text;
  size_t length = strlen(package);
  char path[JZ_NATIVE_PATH_MAX];
  if (!is_directory && strncmp(name, package, length) == 0
      && name[length] == '-' && jz_native_ends_with(name, JZ_NATIVE_EXTENSION)
      && jz_native_join(path, build->directory, name)
      && strcmp(path, build->file) != 0) {
    jz_system_remove(path);
  }
  return true;
}

static bool
jz_native_exists(const char* path)
{
  uint64_t size;
  uint64_t time;
  return jz_system_stat(path, &size, &time);
}

/* Fills in the file of the build, which can be there already */
static bool
jz_native_build_package(jz_native_build* build, const char* cmake)
{
  const jz_manifest* manifest = build->manifest;
  char full[JZ_NATIVE_PATH_MAX];
  char parent[JZ_NATIVE_PATH_MAX];
  char lock_file[JZ_NATIVE_PATH_MAX];
  char name[JZ_NATIVE_PATH_MAX];
  if (!jz_system_absolute(cmake, full, sizeof(full))) {
    char reason[JZ_NATIVE_PATH_MAX];
    jz_utf8_format(reason, sizeof(reason), "%s is missing", cmake);
    jz_native_build_fail(build, reason);
    return false;
  }

  unsigned long long stamp = jz_native_stamp(manifest, full);
  bool fits = jz_native_join(parent, manifest->directory, "build")
           && jz_native_join(build->directory, parent, jz_native_system)
           && jz_native_join(build->log, build->directory, "build.log")
           && jz_native_join(lock_file, build->directory, "build.lock");
  snprintf(name, sizeof(name), "%s" JZ_NATIVE_EXTENSION, manifest->name.text);
  fits = fits && jz_native_join(build->built, build->directory, name);
  snprintf(name, sizeof(name), "%s-%016llx" JZ_NATIVE_EXTENSION,
           manifest->name.text, stamp);
  fits = fits && jz_native_join(build->file, build->directory, name);
  if (!fits) {
    jz_native_build_fail(build, "The path is too long");
    return false;
  }
  if (jz_native_exists(build->file)) {
    return true;
  }

  intptr_t lock = -1;
  if (jz_system_create_directory(parent)
      && jz_system_create_directory(build->directory)) {
    lock = jz_system_lock(lock_file);
  }
  if (lock == -1) {
    char reason[JZ_NATIVE_PATH_MAX];
    jz_utf8_format(reason, sizeof(reason), "Can't write to %s: %s",
                   build->directory, strerror(errno));
    jz_native_build_fail(build, reason);
    return false;
  }

  /* Another process could have built it in the meantime */
  bool ok = jz_native_exists(build->file)
         || (jz_native_configure(build, full) && jz_native_compile(build));
  if (ok) {
    jz_system_list(build->directory, jz_native_clean_entry, build);
  }
  jz_system_unlock(lock);
  return ok;
}

/* Loading */

static const jz_package_export*
jz_native_open(const jz_manifest* manifest, jz_reporter* reporter)
{
  char message[256];
  const jz_package_export* library =
    jz_system_load(manifest->file, "jz_package_info", message, sizeof(message));
  if (library && library->size != sizeof(jz_api)) {
    jz_utf8_format(message, sizeof(message),
                   "It was built for another version of Jazz");
    library = NULL;
  }
  if (!library) {
    jz_report_mistake(reporter, manifest->file, 0, 0,
                      "Can't load %s for the package `%s`: %s", manifest->file,
                      manifest->name.text, message);
    return NULL;
  }

  /* Other threads can use the library already */
  if (*library->api != &jz_native_api) {
    *library->api = &jz_native_api;
  }
  return library;
}

/* Returns false after an error */
static bool
jz_native_find(jz_manifest* manifest,
               const char* cmake,
               jz_arena* arena,
               jz_reporter* reporter)
{
  char path[JZ_NATIVE_PATH_MAX];
  jz_native_build build = {.manifest = manifest, .reporter = reporter};
  const char* file = NULL;
  if (manifest->library) {
    file = jz_native_join(path, manifest->directory, manifest->library) ? path
                                                                        : "";
  } else if (jz_native_join(path, manifest->directory, "CMakeLists.txt")
             && jz_native_exists(path)) {
    if (!cmake) {
      jz_report_mistake(reporter, NULL, 0, 0,
                        "The package `%s` has no library for %s, and this "
                        "program can't build it",
                        manifest->name.text, jz_native_system);
      return false;
    }
    if (!jz_native_build_package(&build, cmake)) {
      return false;
    }
    file = build.file;
  } else if (manifest->systems) {
    jz_report_mistake(reporter, NULL, 0, 0,
                      "The package `%s` has no library for %s, only for %s",
                      manifest->name.text, jz_native_system,
                      manifest->systems);
    return false;
  }
  if (!file) {
    return true;
  }

  char* copy = jz_arena_alloc(arena, strlen(file) + 1);
  if (!copy) {
    jz_report_out_of_memory(reporter);
    return false;
  }
  manifest->file = strcpy(copy, file);
  return true;
}

bool
jz_native_load(jz_manifest* manifest,
               const char* cmake,
               jz_arena* arena,
               jz_reporter* reporter,
               const jz_package_export** out)
{
  *out = NULL;
  jz_mutex_lock(&jz_native_mutex);
  bool ok = jz_native_find(manifest, cmake, arena, reporter);
  if (ok && manifest->file) {
    *out = jz_native_open(manifest, reporter);
    ok = *out != NULL;
  }
  jz_mutex_unlock(&jz_native_mutex);
  return ok;
}
