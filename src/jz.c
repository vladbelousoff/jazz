#include "jz_arena.h"
#include "jz_bytecode.h"
#include "jz_check.h"
#include "jz_compile.h"
#include "jz_lexer.h"
#include "jz_module.h"
#include "jz_names.h"
#include "jz_parser.h"
#include "jz_report.h"
#include "jz_token.h"
#include "jz_util.h"
#include "jz_vm.h"

#include <stdlib.h>
#include <string.h>

bool
jz_program_load(jz_program* program,
                jz_vm* vm,
                const char* directory,
                const char* file,
                const char* disk,
                const char* input)
{
  jz_reporter* reporter = jz_vm_reporter(vm);
  *program = (jz_program){0};

  char* name = NULL;
  if (file) {
    size_t size = strlen(file) + 1;
    name = jz_arena_alloc(&program->arena, size);
    if (!name) {
      jz_report_out_of_memory(reporter);
      return false;
    }
    memcpy(name, file, size);
  }

  jz_arena arena = {0};
  jz_module* modules;
  jz_names names = {0};
  jz_hir_program checked = {0};
  bool debugs = jz_vm_debugger(vm) != NULL;
  bool ok = jz_modules_load(&modules,
                            &program->manifests,
                            debugs ? &program->files : NULL,
                            jz_vm_loader(vm),
                            jz_vm_packages(vm),
                            reporter,
                            &arena,
                            &program->arena,
                            &names,
                            directory,
                            name,
                            disk,
                            input)
         && jz_check(&arena, reporter, modules, &names, program, &checked)
         && jz_compile(&checked, reporter, debugs, program);
  if (!ok) {
    jz_program_free(program);
  }

  jz_names_free(&names);
  jz_modules_free(modules);
  jz_arena_free(&arena);
  return ok;
}

static jz_script*
jz_script_new(jz_vm* vm,
              const char* directory,
              const char* file,
              const char* disk,
              const char* input)
{
  jz_script* script = calloc(1, sizeof(*script));
  if (!script) {
    jz_report_out_of_memory(jz_vm_reporter(vm));
    return NULL;
  }

  script->count = 1;
  script->vm = vm;
  if (!jz_program_load(&script->program, vm, directory, file, disk, input)
      || !jz_script_bind(script)) {
    jz_script_release(script);
    return NULL;
  }

  return script;
}

jz_script*
jz_script_load(jz_vm* vm, const char* path)
{
  jz_arena arena = {0};
  const char* disk;
  const char* input = jz_loader_read(jz_vm_loader(vm), &arena, path, &disk);
  if (!input) {
    jz_report_mistake(jz_vm_reporter(vm), path, 0, 0, "Can't read %s", path);
  }

  size_t length = (size_t)(jz_path_basename(path) - path);
  char* directory = input ? jz_arena_alloc(&arena, length + 1) : NULL;
  if (input && !directory) {
    jz_report_out_of_memory(jz_vm_reporter(vm));
  }

  jz_script* script = NULL;
  if (directory) {
    memcpy(directory, path, length);
    directory[length] = 0;
    script = jz_script_new(vm, directory, path, disk, input);
  }
  jz_arena_free(&arena);
  return script;
}

jz_script*
jz_script_load_text(jz_vm* vm,
                    const char* file,
                    const char* text,
                    size_t length)
{
  jz_arena arena = {0};
  jz_source source = {.arena = &arena};
  if (!jz_source_set(&source, text, length)) {
    jz_report_out_of_memory(jz_vm_reporter(vm));
    return NULL;
  }

  jz_script* script = jz_script_new(vm, "", file, NULL, source.text);
  jz_arena_free(&arena);
  return script;
}
