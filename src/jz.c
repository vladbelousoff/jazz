#include "jz_arena.h"
#include "jz_ast_json.h"
#include "jz_bytecode.h"
#include "jz_check.h"
#include "jz_compile.h"
#include "jz_lexer.h"
#include "jz_log.h"
#include "jz_memory.h"
#include "jz_module.h"
#include "jz_names.h"
#include "jz_parser.h"
#include "jz_token.h"
#include "jz_tools.h"
#include "jz_vm.h"

#include <string.h>

/* The file is only for messages, and can be NULL */
static bool
jz_load(const jz_vm* vm,
        const char* file,
        const char* input,
        jz_program* program)
{
  *program = (jz_program){0};

  char* name = NULL;
  if (file) {
    size_t size = strlen(file) + 1;
    name = jz_arena_alloc(&program->arena, size);
    if (!name) {
      jz_log(JZ_LOG_ERR, "Out of memory");
      return false;
    }
    memcpy(name, file, size);
  }

  jz_arena arena = {0};
  jz_module* modules;
  jz_names names = {0};
  jz_hir_program checked = {0};
  bool ok = jz_modules_load(&modules, jz_vm_loader(vm), &arena,
                            &program->arena, &names, name, input)
         && jz_check(&arena, modules, &names, program, &checked)
         && jz_compile(&checked, program);
  if (!ok) {
    jz_program_free(program);
  }

  jz_names_free(&names);
  jz_modules_free(modules);
  jz_arena_free(&arena);
  return ok;
}

static jz_script*
jz_script_new(jz_vm* vm, const char* file, const char* input)
{
  jz_script* script = jz_calloc(1, sizeof(*script));
  if (!script) {
    jz_log(JZ_LOG_ERR, "Out of memory");
    return NULL;
  }

  script->count = 1;
  script->vm = vm;
  if (!jz_load(vm, file, input, &script->program) || !jz_script_bind(script)) {
    jz_script_release(script);
    return NULL;
  }

  return script;
}

jz_script*
jz_script_load(jz_vm* vm, const char* path)
{
  jz_arena arena = {0};
  const char* input = jz_loader_read(jz_vm_loader(vm), &arena, path);
  if (!input) {
    jz_log(JZ_LOG_ERR, "Can't read %s", path);
  }

  jz_script* script = input ? jz_script_new(vm, path, input) : NULL;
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
    jz_log(JZ_LOG_ERR, "Out of memory");
    return NULL;
  }

  jz_script* script = jz_script_new(vm, file, source.text);
  jz_arena_free(&arena);
  return script;
}

void
jz_print_leaks(void)
{
  jz_memory_report();
}

bool
jz_print_bytecode(jz_vm* vm, const char* text)
{
  jz_program program;
  if (!jz_load(vm, NULL, text, &program)) {
    return false;
  }

  jz_program_print(stdout, &program);
  jz_program_free(&program);
  return true;
}

bool
jz_print_ast(const char* text)
{
  jz_token_array tokens;
  if (!jz_tokenize(&tokens, text, NULL, NULL)) {
    return false;
  }

  jz_arena arena = {0};
  jz_ast_node* program = jz_parse(&arena, &tokens, NULL);
  bool ok = program && jz_ast_json_write(stdout, program);

  jz_arena_free(&arena);
  jz_token_array_clear(&tokens);
  return ok;
}
