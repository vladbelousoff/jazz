#ifdef __linux__
#define _POSIX_C_SOURCE 200809L /* For readlink */
#endif

#include "jz.h"
#include "src/jz_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

#define JAZZ_PATH_MAX 4096

#ifdef JAZZ_EMBED_LIBRARY
const char*
jazz_embedded_library(const char* path);
#endif

static char*
jazz_read_file(const char* path)
{
  FILE* f = fopen(path, "rb");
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
  DWORD length = GetModuleFileNameA(NULL, buffer, (DWORD)size);
  ok = length > 0 && length < size;
#elif defined(__APPLE__)
  uint32_t capacity = (uint32_t)size;
  ok = _NSGetExecutablePath(buffer, &capacity) == 0;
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

/* The library comes first, so that no script can replace it */
static bool
jazz_load(jz_source* source, const char* path, void* user)
{
#ifdef JAZZ_EMBED_LIBRARY
  (void)user;
  const char* text = jazz_embedded_library(path);
  if (text) {
    return jz_source_set(source, text, strlen(text));
  }
#else
  const char* directory = user;
  char file[JAZZ_PATH_MAX];
  int length = snprintf(file, sizeof(file), "%slib/%s", directory, path);
  if (length > 0 && (size_t)length < sizeof(file)
      && jz_source_read(source, file)) {
    return true;
  }
#endif

  return jz_source_read(source, path);
}

static bool
jazz_run(const char* input,
         char* directory,
         bool (*run)(jz_vm* vm, const char* input))
{
  jz_vm* vm = jz_vm_new();
  if (!vm) {
    fprintf(stderr, "Out of memory\n");
    return false;
  }

  jz_vm_set_loader(vm, jazz_load, directory);
  bool ok = run(vm, input);
  jz_vm_free(vm);
  return ok;
}

int
main(int argc, char* argv[])
{
  bool (*run)(jz_vm*, const char*) = jz_vm_exec;
  bool dump_ast = false;
  const char* path = NULL;
  bool valid = true;

  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--ast") == 0) {
      dump_ast = true;
    } else if (strcmp(argv[i], "--bytecode") == 0) {
      run = jz_vm_dump_bytecode;
    } else if (argv[i][0] == '-' || path) {
      valid = false;
    } else {
      path = argv[i];
    }
  }

  if (!valid || !path) {
    fprintf(stderr, "Usage: %s [--ast | --bytecode] <file>\n",
            jz_path_basename(argv[0]));
    return 1;
  }

  char directory[JAZZ_PATH_MAX];
  if (!jazz_find_directory(argv[0], directory, sizeof(directory))) {
    fprintf(stderr, "The path of %s is too long\n", argv[0]);
    return 1;
  }

  char* input = jazz_read_file(path);
  if (!input) {
    return 1;
  }

  bool ok = jz_init();
  if (ok) {
    ok = dump_ast ? jz_dump_ast(input) : jazz_run(input, directory, run);
    jz_shutdown();
  }

  free(input);

  return !ok;
}
