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

const char*
jz_native_system(void)
{
  return JZ_NATIVE_OS "-" JZ_NATIVE_CPU;
}

static jz_mutex jz_native_mutex = JZ_MUTEX_INIT;

/* Building */

typedef struct
{
  const jz_manifest* manifest;
  jz_reporter* reporter;
  const char* problem; /* Of the finished library, or empty */
  char directory[JZ_NATIVE_PATH_MAX];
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
jz_native_stamp(const jz_manifest* manifest, const char* include)
{
  const char* const directories[] = {manifest->directory, include};
  uint64_t stamp = jz_id_of(JZ_VERSION);
  for (size_t i = 0; i < jz_countof(directories); ++i) {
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
                    "Can't build the package `%s`: %s%s%s",
                    build->manifest->name.text, reason,
                    *build->problem ? "\nIts finished library doesn't work: "
                                    : "",
                    build->problem);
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
jz_native_configure(const jz_native_build* build, const char* include)
{
  char jazz[JZ_NATIVE_PATH_MAX + 16];
  snprintf(jazz, sizeof(jazz), "-DJazz_DIR=%s", include);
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

/* Also creates the directories that it is in */
static bool
jz_native_create_directory(const char* path)
{
  char copy[JZ_NATIVE_PATH_MAX];
  strcpy(copy, path);
  for (char* c = copy + (*copy != 0); *c; ++c) {
    if (*c == '/') {
      *c = 0;
      jz_system_create_directory(copy);
      *c = '/';
    }
  }

  return jz_system_create_directory(copy);
}

static bool
jz_native_set_directory(jz_native_build* build,
                        const char* directory,
                        uint64_t stamp)
{
  const char* package = build->manifest->name.text;
  char built[JZ_NATIVE_PATH_MAX];
  char file[JZ_NATIVE_PATH_MAX];
  snprintf(built, sizeof(built), "%s" JZ_NATIVE_EXTENSION, package);
  snprintf(file, sizeof(file), "%s-%016llx" JZ_NATIVE_EXTENSION, package,
           (unsigned long long)stamp);
  return jz_native_join(build->directory, directory, jz_native_system())
      && jz_native_join(build->log, build->directory, "build.log")
      && jz_native_join(build->built, build->directory, built)
      && jz_native_join(build->file, build->directory, file);
}

/* For packages that the user can't write to. Each place has its own */
static bool
jz_native_set_cache(jz_native_build* build, uint64_t stamp)
{
  const jz_manifest* manifest = build->manifest;
  char full[JZ_NATIVE_PATH_MAX];
  char cache[JZ_NATIVE_PATH_MAX];
  char directory[JZ_NATIVE_PATH_MAX];
  return jz_system_absolute(manifest->directory, full, sizeof(full))
      && jz_system_cache_directory(cache, sizeof(cache))
      && (size_t)snprintf(directory, sizeof(directory), "%s/jazz/%s-%016llx",
                          cache, manifest->name.text,
                          (unsigned long long)jz_id_of(full))
           < sizeof(directory)
      && jz_native_set_directory(build, directory, stamp);
}

static intptr_t
jz_native_lock(const jz_native_build* build)
{
  char file[JZ_NATIVE_PATH_MAX];
  return jz_native_join(file, build->directory, "build.lock")
          && jz_native_create_directory(build->directory)
         ? jz_system_lock(file)
         : -1;
}

/* Fills in the file of the build, which can be there already */
static bool
jz_native_build_package(jz_native_build* build, const char* include)
{
  char full[JZ_NATIVE_PATH_MAX];
  char directory[JZ_NATIVE_PATH_MAX];
  char reason[JZ_NATIVE_PATH_MAX];
  if (!jz_system_absolute(include, full, sizeof(full))) {
    jz_utf8_format(reason, sizeof(reason), "%s is missing", include);
    jz_native_build_fail(build, reason);
    return false;
  }

  uint64_t stamp = jz_native_stamp(build->manifest, full);
  if (!jz_native_join(directory, build->manifest->directory, "build")
      || !jz_native_set_directory(build, directory, stamp)) {
    jz_native_build_fail(build, "The path is too long");
    return false;
  }
  if (jz_native_exists(build->file)) {
    return true;
  }

  intptr_t lock = jz_native_lock(build);
  if (lock == -1) {
    jz_utf8_format(reason, sizeof(reason), "Can't write to %s: %s",
                   build->directory, strerror(errno));
    if (jz_native_set_cache(build, stamp)) {
      if (jz_native_exists(build->file)) {
        return true;
      }
      lock = jz_native_lock(build);
    }
  }
  if (lock == -1) {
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

/* Returns NULL with a message when the library doesn't work */
static jz_package_init_fn
jz_native_open(const char* file, char* message, size_t size)
{
#if JZ_SHARED
  typedef const char* (*jz_package_version_fn)(void);
  jz_utf8_format(message, size, "It has no `JZ_PACKAGE(vm)`");
  jz_package_version_fn version = (jz_package_version_fn)jz_system_load(
    file, "jz_package_version", message, size);
  if (!version) {
    return NULL;
  }
  if (strcmp(version(), JZ_VERSION) != 0) {
    jz_utf8_format(message, size, "It was built for Jazz %s, but this is %s",
                   version(), JZ_VERSION);
    return NULL;
  }

  return (jz_package_init_fn)jz_system_load(file, "jz_package_init", message,
                                            size);
#else
  /* It would bring another Jazz, which doesn't know the values of this one */
  (void)file;
  jz_utf8_format(message, size, "This program was built without JZ_SHARED");
  return NULL;
#endif
}

/* Fills in the path, and NULL if there is no library. Returns false after an error */
static bool
jz_native_find(const jz_manifest* manifest,
               const char* include,
               jz_reporter* reporter,
               char* path,
               jz_package_init_fn* out)
{
  *out = NULL;
  char message[256] = "";
  if (manifest->library) {
    if (jz_native_join(path, manifest->directory, manifest->library)) {
      *out = jz_native_open(path, message, sizeof(message));
    } else {
      jz_utf8_format(message, sizeof(message), "The path is too long");
    }
    if (*out) {
      return true;
    }
  }

  char source[JZ_NATIVE_PATH_MAX];
  bool has_source =
    jz_native_join(source, manifest->directory, "CMakeLists.txt")
    && jz_native_exists(source);
  if (has_source && include && JZ_SHARED) {
    jz_native_build build = {
      .manifest = manifest,
      .reporter = reporter,
      .problem = message,
    };
    if (!jz_native_build_package(&build, include)) {
      return false;
    }

    strcpy(path, build.file);
    *out = jz_native_open(path, message, sizeof(message));
    if (*out) {
      return true;
    }
  } else if (!manifest->library) {
    if (has_source) {
      jz_report_mistake(reporter, NULL, 0, 0,
                        "The package `%s` has no library for %s, and this "
                        "program can't build it",
                        manifest->name.text, jz_native_system());
    } else if (manifest->systems) {
      jz_report_mistake(reporter, NULL, 0, 0,
                        "The package `%s` has no library for %s, only for %s",
                        manifest->name.text, jz_native_system(),
                        manifest->systems);
    }
    return !has_source && !manifest->systems;
  }

  jz_report_mistake(reporter, path, 0, 0,
                    "Can't load %s for the package `%s`: %s", path,
                    manifest->name.text, message);
  return false;
}

bool
jz_native_load(jz_manifest* manifest,
               const char* include,
               jz_arena* arena,
               jz_reporter* reporter,
               jz_package_init_fn* out)
{
  char path[JZ_NATIVE_PATH_MAX] = "";
  jz_mutex_lock(&jz_native_mutex);
  bool ok = jz_native_find(manifest, include, reporter, path, out);
  jz_mutex_unlock(&jz_native_mutex);
  if (!*out) {
    return ok;
  }

  char* copy = jz_arena_alloc(arena, strlen(path) + 1);
  if (!copy) {
    jz_report_out_of_memory(reporter);
    return false;
  }
  manifest->file = strcpy(copy, path);
  return true;
}
