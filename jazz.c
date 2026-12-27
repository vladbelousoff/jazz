#include "jz.h"
#include "src/jz_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static int
jazz_main(int argc, char* argv[])
{
  bool (*run)(const char*) = jz_exec;
  const char* path = NULL;
  bool valid = true;

  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--ast") == 0) {
      run = jz_dump_ast;
    } else if (strcmp(argv[i], "--bytecode") == 0) {
      run = jz_dump_bytecode;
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

  char* input = jazz_read_file(path);
  if (!input) {
    return 1;
  }

  bool ok = run(input);
  free(input);

  return !ok;
}

int
main(int argc, char* argv[])
{
  return jz_main(argc, argv, jazz_main);
}
