#include "jz.h"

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
#include "jz_vm.h"

bool
jz_init(void)
{
  return jz_memory_init();
}

void
jz_shutdown(void)
{
  jz_memory_shutdown();
}

static bool
jz_load(const jz_vm* vm, const char* input, jz_program* program)
{
  *program = (jz_program){0};

  jz_arena arena = {0};
  jz_module* modules;
  jz_names names = {0};
  jz_hir_program checked = {0};
  bool ok = jz_modules_load(&modules, jz_vm_loader(vm), &arena,
                            &program->arena, &names, input)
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

bool
jz_vm_exec(jz_vm* vm, const char* input)
{
  jz_program program;
  if (!jz_load(vm, input, &program)) {
    return false;
  }

  bool ok = jz_vm_run(vm, &program);
  jz_program_free(&program);
  return ok;
}

bool
jz_exec(const char* input)
{
  jz_vm* vm = jz_vm_new();
  if (!vm) {
    jz_log(JZ_LOG_ERR, "Out of memory");
    return false;
  }

  bool ok = jz_vm_exec(vm, input);
  jz_vm_free(vm);
  return ok;
}

bool
jz_vm_dump_bytecode(jz_vm* vm, const char* input)
{
  jz_program program;
  if (!jz_load(vm, input, &program)) {
    return false;
  }

  jz_program_print(stdout, &program);
  jz_program_free(&program);
  return true;
}

bool
jz_dump_ast(const char* input)
{
  jz_token_array tokens;
  if (!jz_tokenize(&tokens, input, NULL, NULL)) {
    return false;
  }

  jz_arena arena = {0};
  jz_ast_node* program = jz_parse(&arena, &tokens, NULL);
  bool ok = program && jz_ast_json_write(stdout, program);

  jz_arena_free(&arena);
  jz_token_array_clear(&tokens);
  return ok;
}
