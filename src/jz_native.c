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

/* How a library is compiled, and what it links to. Packages need nothing that is
 * missing on other computers, and can't get in each other's way */
#if defined(_MSC_VER)
#define JZ_NATIVE_ARGS      ""
#define JZ_NATIVE_LINK_ARGS ""
#define JZ_NATIVE_LIBRARY   "jz.lib"
#elif defined(_WIN32)
#define JZ_NATIVE_ARGS      ""
#define JZ_NATIVE_LINK_ARGS "'-static', "
#define JZ_NATIVE_LIBRARY   "libjz.dll.a"
#else
#define JZ_NATIVE_ARGS      "'-fvisibility=hidden', "
/* Only for what uses Jazz, so not for the programs that Meson tries out */
#define JZ_NATIVE_LINK_ARGS "'-Wl,--as-needed', "
#define JZ_NATIVE_LIBRARY   "libjz" JZ_NATIVE_EXTENSION
#endif

#define JZ_NATIVE_MESON     "meson" /* The directory where Meson builds */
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
  char include[JZ_NATIVE_PATH_MAX];   /* Of Jazz */
  char library[JZ_NATIVE_PATH_MAX];   /* Of Jazz, to link to */
  char directory[JZ_NATIVE_PATH_MAX]; /* Where Meson runs */
  char meson[JZ_NATIVE_PATH_MAX];     /* Where it builds, inside of that */
  char file[JZ_NATIVE_PATH_MAX];      /* The library of the package */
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
jz_native_exists(const char* path)
{
  uint64_t size;
  uint64_t time;
  return jz_system_stat(path, &size, &time);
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
jz_native_stamp(const jz_native_build* build)
{
  const char* const directories[] = {
    build->manifest->directory,
    build->include,
  };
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

static void
jz_native_fail_missing(const jz_native_build* build, const char* path)
{
  char reason[JZ_NATIVE_PATH_MAX];
  jz_utf8_format(reason, sizeof(reason), "%s is missing", path);
  jz_native_build_fail(build, reason);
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
  char found[512] = "Meson failed";
  FILE* log = jz_system_open(build->log, "rb");
  while (log && fgets(line, sizeof(line), log)) {
    const char* text = jz_native_trim(line);
    if (jz_native_contains(text, "error:")
        || jz_native_contains(text, ": error ")) {
      /* Only the way from the build directory to the package starts with a dot */
      size_t way = *text == '.' ? strspn(text, "./\\") : 0;
      jz_utf8_format(found, sizeof(found), "%s", text + way);
      break;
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
  FILE* log = jz_system_open(build->log, "wb");
  const jz_system_command command = {
    .args = args,
    .directory = build->directory,
    .output = log,
    .errors = log,
  };
  int code = 0;
  bool has_run = log && jz_system_run(&command, &code);
  if (!has_run) {
    jz_native_build_fail(build, log && errno == ENOENT
                                  ? "It needs Meson, which isn't installed"
                                  : strerror(errno));
  }
  if (log) {
    fclose(log);
  }
  *ok = code == 0;
  return has_run;
}

/* An option for Meson, with a list of arguments that ends with the path */
static void
jz_native_option(char* option, const char* start, const char* path)
{
  size_t length = (size_t)sprintf(option, "%s", start);
  for (; *path; ++path) {
    if (*path == '\\' || *path == '\'') {
      option[length++] = '\\';
    }
    option[length++] = *path;
  }
  strcpy(option + length, "']");
}

/* `mode` is what to do with an earlier build, or NULL */
static bool
jz_native_setup(const jz_native_build* build,
                const char* source,
                const char* mode,
                bool* ok)
{
  char options[4][2 * JZ_NATIVE_PATH_MAX + 64];
  jz_native_option(options[0], "-Dc_args=[" JZ_NATIVE_ARGS "'-I",
                   build->include);
  jz_native_option(options[1], "-Dcpp_args=[" JZ_NATIVE_ARGS "'-I",
                   build->include);
  jz_native_option(options[2], "-Dc_link_args=[" JZ_NATIVE_LINK_ARGS "'",
                   build->library);
  jz_native_option(options[3], "-Dcpp_link_args=[" JZ_NATIVE_LINK_ARGS "'",
                   build->library);
  const char* const args[] = {
    "meson",
    "setup",
    JZ_NATIVE_MESON,
    source,
    "--buildtype=release",
    "-Db_ndebug=true",
    "-Db_colorout=never",
    options[0],
    options[1],
#ifndef __APPLE__ /* There, a library finds Jazz in the program */
    options[2],
    options[3],
#endif
#ifdef _MSC_VER
    "--vsenv",
    "-Db_vscrt=mt",
#endif
    mode,
    NULL,
  };
  return jz_native_run(build, args, ok);
}

static bool
jz_native_configure(const jz_native_build* build)
{
  char path[JZ_NATIVE_PATH_MAX];
  char source[JZ_NATIVE_PATH_MAX];
  if (!jz_native_exists(build->library)) {
    jz_native_fail_missing(build, build->library);
    return false;
  }
  if (!jz_system_absolute(build->manifest->directory, source, sizeof(source))) {
    jz_native_fail_missing(build, build->manifest->directory);
    return false;
  }

  /* The package or Jazz could have been moved since then */
  bool is_again = jz_native_join(path, build->meson, "meson-private/coredata.dat")
               && jz_native_exists(path);
  bool ok;
  if (!jz_native_setup(build, source, is_again ? "--reconfigure" : NULL, &ok)
      || (!ok && is_again
          && !jz_native_setup(build, source, "--wipe", &ok))) {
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
  const char* const args[] = {"meson", "compile", "-C", JZ_NATIVE_MESON, NULL};
  bool ok;
  if (!jz_native_run(build, args, &ok)) {
    return false;
  }
  if (!ok) {
    jz_native_report_log(build);
    return false;
  }

  /* Meson decides about the prefix, which depends on the compiler */
  const char* const prefixes[] = {"", "lib"};
  for (size_t i = 0; i < jz_countof(prefixes); ++i) {
    char name[JZ_NATIVE_PATH_MAX];
    char built[JZ_NATIVE_PATH_MAX];
    snprintf(name, sizeof(name), "%s%s" JZ_NATIVE_EXTENSION, prefixes[i],
             build->manifest->name.text);
    if (jz_native_join(built, build->meson, name)
        && jz_system_rename(built, build->file)) {
      return true;
    }
  }

  char reason[JZ_NATIVE_PATH_MAX];
  jz_utf8_format(reason, sizeof(reason),
                 "Its meson.build needs `shared_module('%s', ...)`",
                 build->manifest->name.text);
  jz_native_build_fail(build, reason);
  return false;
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
jz_native_set_file(jz_native_build* build, uint64_t stamp)
{
  char name[JZ_NATIVE_PATH_MAX];
  snprintf(name, sizeof(name), "%s-%016llx" JZ_NATIVE_EXTENSION,
           build->manifest->name.text, (unsigned long long)stamp);
  return jz_native_join(build->file, build->directory, name);
}

static bool
jz_native_set_directory(jz_native_build* build,
                        const char* directory,
                        uint64_t stamp)
{
  return jz_native_join(build->directory, directory, jz_native_system())
      && jz_native_join(build->log, build->directory, "build.log")
      && jz_native_join(build->meson, build->directory, JZ_NATIVE_MESON)
      && jz_native_set_file(build, stamp);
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
jz_native_build_package(jz_native_build* build, const char* jazz)
{
  char full[JZ_NATIVE_PATH_MAX];
  char directory[JZ_NATIVE_PATH_MAX];
  char reason[JZ_NATIVE_PATH_MAX];
  if (!jz_system_absolute(jazz, full, sizeof(full))) {
    jz_native_fail_missing(build, jazz);
    return false;
  }
  if (!jz_native_join(build->include, full, "include")
      || !jz_native_join(build->library, full, JZ_NATIVE_LIBRARY)) {
    jz_native_build_fail(build, "The path is too long");
    return false;
  }

  uint64_t stamp = jz_native_stamp(build);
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
         || (jz_native_configure(build)
             /* Meson downloads subprojects into the package */
             && jz_native_set_file(build, jz_native_stamp(build))
             && jz_native_compile(build));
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
  jz_utf8_format(message, size, "This program has Jazz inside, not as a shared library");
  return NULL;
#endif
}

/* Fills in the path, and NULL if there is no library. Returns false after an error */
static bool
jz_native_find(const jz_manifest* manifest,
               const char* jazz,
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
    jz_native_join(source, manifest->directory, "meson.build")
    && jz_native_exists(source);
  if (has_source && jazz && JZ_SHARED) {
    jz_native_build build = {
      .manifest = manifest,
      .reporter = reporter,
      .problem = message,
    };
    if (!jz_native_build_package(&build, jazz)) {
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
               const char* jazz,
               jz_arena* arena,
               jz_reporter* reporter,
               jz_package_init_fn* out)
{
  char path[JZ_NATIVE_PATH_MAX] = "";
  jz_mutex_lock(&jz_native_mutex);
  bool ok = jz_native_find(manifest, jazz, reporter, path, out);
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
