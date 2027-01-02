#ifdef __linux__
#define _POSIX_C_SOURCE 200809L /* For readlink */
#endif

#include "jazz_print.h"
#include "src/jz_native.h"
#include "src/jz_vm.h"
#include "src/jz_system.h"
#include "src/jz_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>

#include <shellapi.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <unistd.h>
#elif defined(__EMSCRIPTEN__)
#include "web/host.h"
#endif

#define JAZZ_PATH_MAX 4096

/* On Windows, a file can't be used outside of the library that opened it */
static FILE*
jazz_open(const char* path)
{
#ifdef _WIN32
  wchar_t wide[JAZZ_PATH_MAX];
  return MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, JAZZ_PATH_MAX)
         ? _wfopen(wide, L"rb")
         : NULL;
#else
  return fopen(path, "rb");
#endif
}

static char*
jazz_read_file(const char* path)
{
  FILE* f = jazz_open(path);
  if (!f) {
    perror(path);
    return NULL;
  }

  char* buffer = NULL;
  if (fseek(f, 0, SEEK_END) != 0) {
    goto fail;
  }

  long file_size = ftell(f);
  if (file_size < 0 || fseek(f, 0, SEEK_SET) != 0) {
    goto fail;
  }

  size_t size = (size_t)file_size;
  buffer = malloc(size + 1);
  if (!buffer) {
    goto fail;
  }

  if (fread(buffer, 1, size, f) != size) {
    goto fail;
  }

  buffer[size] = 0;
  fclose(f);

  return buffer;

fail:
  free(buffer);
  fclose(f);

  return NULL;
}

static bool
jazz_find_directory(const char* arg, char* buffer, size_t size)
{
  bool ok = false;
#ifdef _WIN32
  wchar_t wide[JAZZ_PATH_MAX];
  DWORD written = GetModuleFileNameW(NULL, wide, JAZZ_PATH_MAX);
  ok = written > 0 && written < JAZZ_PATH_MAX;
  if (ok) {
    ok = WideCharToMultiByte(CP_UTF8, 0, wide, -1, buffer, (int)size, NULL,
                             NULL)
       > 0;
  }
#elif defined(__APPLE__)
  uint32_t capacity = (uint32_t)size;
  /* Unlike on Linux, this can be a link to the program */
  ok = _NSGetExecutablePath(buffer, &capacity) == 0
    && jz_system_absolute(buffer, buffer, size);
#elif defined(__linux__)
  ssize_t written = readlink("/proc/self/exe", buffer, size);
  ok = written > 0 && (size_t)written < size;
  if (ok) {
    buffer[written] = 0;
  }
#endif

  if (!ok) {
    int length = snprintf(buffer, size, "%s", arg);
    if (length < 0 || (size_t)length >= size) {
      return false;
    }
  }

  size_t length = (size_t)(jz_path_basename(buffer) - buffer);
  if (length > 0) {
    buffer[length] = 0;
    return true;
  }

  return snprintf(buffer, size, "./") > 0;
}

/* Where imports come from. The first two are empty or end with a slash */
typedef struct
{
  char jazz[JAZZ_PATH_MAX];
  char script[JAZZ_PATH_MAX];
  const char* packages; /* From the command line, or NULL */
} jazz_directories;

static bool
jazz_read_from(jz_source* source,
               const char* directory,
               const char* subdirectory,
               const char* path)
{
  char file[2 * JAZZ_PATH_MAX];
  int length =
    snprintf(file, sizeof(file), "%s%s%s", directory, subdirectory, path);
  return length > 0 && (size_t)length < sizeof(file)
      && jz_source_read(source, file);
}

/* Whether the directory from the command line has the package of this file */
static bool
jazz_is_installed(const jazz_directories* directories, const char* path)
{
  if (!directories->packages) {
    return false;
  }

  char manifest[2 * JAZZ_PATH_MAX];
  int length = snprintf(manifest, sizeof(manifest), "%s/%.*s/jazz.json",
                        directories->packages, (int)strcspn(path, "/."), path);
  uint64_t size;
  uint64_t time;
  return length > 0 && (size_t)length < sizeof(manifest)
      && jz_system_stat(manifest, &size, &time);
}

/*
 * The library comes first, so that no script can replace it. What isn't here can
 * still be a package.
 */
static bool
jazz_load(jz_source* source, const char* path, void* user)
{
  if (!jz_source_is_import(source)) {
    return jz_source_read(source, path);
  }

  const jazz_directories* directories = user;
  return jazz_read_from(source, directories->jazz, "lib/", path)
      || (!jazz_is_installed(directories, path)
          && jazz_read_from(source, directories->script, "", path));
}

static bool
jazz_add_packages(jz_vm* vm, const jazz_directories* directories)
{
  if (directories->packages
      && !jz_vm_add_packages(vm, directories->packages)) {
    return false;
  }

  const char* const parents[] = {directories->script, directories->jazz};
  for (size_t i = 0; i < jz_countof(parents); ++i) {
    char directory[JAZZ_PATH_MAX + sizeof("packages")];
    snprintf(directory, sizeof(directory), "%spackages", parents[i]);
    if (!jz_vm_add_packages(vm, directory)) {
      return false;
    }
  }

  return jz_vm_build_packages(vm, directories->jazz);
}

/* What follows the script on the command line */
typedef struct
{
  char** items;
  int count;
} jazz_args;

static bool
jazz_get_args(jz_script* script,
              const jz_value* args,
              size_t arg_count,
              jz_value* result,
              void* user)
{
  (void)script;
  (void)args;
  (void)arg_count;
  const jazz_args* script_args = user;
  bool ok = jz_new_array(result);
  for (int i = 0; ok && i < script_args->count; ++i) {
    const char* text = script_args->items[i];
    jz_value arg;
    ok = jz_new_string(text, strlen(text), &arg)
      && jz_array_push(result, arg);
  }
  return ok;
}

static bool
jazz_wait_for_debugger(jz_vm* vm, uint16_t port)
{
#ifdef __EMSCRIPTEN__
  (void)port; /* The page knows already */
#else
  fprintf(stderr, "Waiting for a debugger on port %u\n", port);
#endif
  return jz_vm_wait_for_debugger(vm);
}

/*
 * Finds the mistakes without running anything, also in a script of another
 * program, whose functions aren't here. The errors have the file, because a
 * tool can check many.
 */
static bool
jazz_check(jz_vm* vm, const char* path, const char* input)
{
  jz_program program;
  if (!jz_program_load(&program, vm, "", path, NULL, input)) {
    return false;
  }

  jz_program_free(&program);
  return true;
}

typedef enum
{
  JAZZ_RUN,
  JAZZ_CHECK,
  JAZZ_PRINT_AST,
  JAZZ_PRINT_BYTECODE,
} jazz_mode;

static bool
jazz_run(const char* path,
         const char* input,
         jazz_directories* directories,
         jazz_args* args,
         const char* debug,
         jazz_mode mode)
{
  jz_vm* vm = jz_vm_new();
  if (!vm) {
    fprintf(stderr, "Out of memory\n");
    return false;
  }

  jz_vm_set_loader(vm, jazz_load, directories, NULL);
  bool ok = jz_vm_register(vm, "process.args", "() -> [string]", jazz_get_args,
                           args, NULL)
         && jazz_add_packages(vm, directories);
#ifdef __EMSCRIPTEN__
  ok = ok && jazz_register_host(vm);
#endif
  if (ok && mode == JAZZ_PRINT_BYTECODE) {
    ok = jazz_print_bytecode(vm, input);
  } else if (ok && mode == JAZZ_CHECK) {
    ok = jazz_check(vm, path, input);
  } else if (ok) {
    uint16_t port = debug ? jz_vm_debug(vm, debug) : 0;
    jz_script* script = NULL;
    if (port || !debug) {
      /* Errors only need the file when there are others, but a debugger always */
      script =
        jz_script_load_text(vm, debug ? path : NULL, input, strlen(input));
    }
    ok = script && (!debug || jazz_wait_for_debugger(vm, port))
      && jz_script_run(script);
    jz_script_release(script);
  }
  jz_vm_free(vm);
  return ok;
}

#ifdef _WIN32
/*
 * The arguments of main use the code page of the system, which can't have all
 * characters. Returns UTF-8 in a single block of memory, or NULL.
 */
static char**
jazz_read_args(int* count)
{
  wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), count);
  if (!wide) {
    return NULL;
  }

  /* One unit of UTF-16 needs up to three bytes */
  size_t size = (size_t)*count * sizeof(char*);
  for (int i = 0; i < *count; ++i) {
    size += wcslen(wide[i]) * 3 + 1;
  }

  char** args = malloc(size);
  if (args) {
    char* text = (char*)(args + *count);
    char* end = (char*)args + size;
    for (int i = 0; i < *count; ++i) {
      args[i] = text;
      text += WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text,
                                  (int)(end - text), NULL, NULL);
    }
  }
  LocalFree(wide);
  return args;
}
#endif

static void
jazz_print_help(void)
{
  printf("Usage: jazz [<option>...] <file> [<argument>...]\n"
         "\n"
         "Runs a script, which gets all arguments after its path.\n"
         "\n"
         "  --ast                    Prints the syntax tree as JSON\n"
         "  --bytecode               Prints the compiled instructions\n"
         "  --check                  Finds mistakes without running the script\n"
         "  --debug [<host>:]<port>  Waits for a debugger, then runs the script\n"
         "  --help                   Prints this\n"
         "  --packages <directory>   Also looks for packages in this directory\n"
         "  --version                Prints the version and the system\n");
}

static bool
jazz_main(int argc, char* argv[])
{
  jazz_mode mode = JAZZ_RUN;
  const char* path = NULL;
  const char* packages = NULL;
  const char* debug = NULL;
  bool valid = true;
  jazz_args args = {0};

  /* The script gets everything after its path, also options */
  for (int i = 1; i < argc && !path; ++i) {
    if (strcmp(argv[i], "--version") == 0) {
      printf("jazz %s %s\n", JZ_VERSION, jz_native_system());
      return true;
    }
    if (strcmp(argv[i], "--help") == 0) {
      jazz_print_help();
      return true;
    }
    if (strcmp(argv[i], "--ast") == 0) {
      mode = JAZZ_PRINT_AST;
    } else if (strcmp(argv[i], "--bytecode") == 0) {
      mode = JAZZ_PRINT_BYTECODE;
    } else if (strcmp(argv[i], "--check") == 0) {
      mode = JAZZ_CHECK;
    } else if (strcmp(argv[i], "--packages") == 0 && i + 1 < argc) {
      packages = argv[++i];
    } else if (strcmp(argv[i], "--debug") == 0 && i + 1 < argc) {
      debug = argv[++i];
    } else if (argv[i][0] == '-') {
      valid = false;
    } else {
      path = argv[i];
      args = (jazz_args){argv + i + 1, argc - i - 1};
    }
  }

  if (!valid || !path || (debug && mode != JAZZ_RUN)) {
    fprintf(stderr,
            "Usage: jazz [<option>...] <file> [<argument>...]\n"
            "`jazz --help` lists the options\n");
    return false;
  }

  uint64_t size;
  uint64_t time;
  if (packages && !jz_system_stat(packages, &size, &time)) {
    fprintf(stderr, "There is no directory %s\n", packages);
    return false;
  }

  jazz_directories directories = {.packages = packages};
  if (!jazz_find_directory(argv[0], directories.jazz,
                           sizeof(directories.jazz))) {
    fprintf(stderr, "The path of %s is too long\n", argv[0]);
    return false;
  }

  size_t length = (size_t)(jz_path_basename(path) - path);
  if (length >= sizeof(directories.script)) {
    fprintf(stderr, "The path of the script is too long\n");
    return false;
  }
  memcpy(directories.script, path, length);
  directories.script[length] = 0;

  char* input = jazz_read_file(path);
  if (!input) {
    return false;
  }

  bool ok = mode == JAZZ_PRINT_AST
            ? jazz_print_ast(input)
            : jazz_run(path, input, &directories, &args, debug, mode);
  free(input);
  return ok;
}

int
main(int argc, char* argv[])
{
#ifdef _WIN32
  argv = jazz_read_args(&argc);
  if (!argv) {
    fprintf(stderr, "Can't read the arguments\n");
    return 1;
  }
#endif

  bool ok = jazz_main(argc, argv);

#ifdef _WIN32
  free(argv);
#endif
  return !ok;
}
