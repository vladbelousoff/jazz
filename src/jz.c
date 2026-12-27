#include "jz.h"

#include "jz_arena.h"
#include "jz_ast_json.h"
#include "jz_bytecode.h"
#include "jz_check.h"
#include "jz_compile.h"
#include "jz_lexer.h"
#include "jz_log.h"
#include "jz_memory.h"
#include "jz_parser.h"
#include "jz_token.h"
#include "jz_vm.h"

static bool
jz_core_init(void)
{
  if (!jz_memory_init())
    return false;

  return true;
}

static void
jz_core_shutdown(void)
{
  jz_memory_shutdown();
}

int
jz_main(int argc, char** argv, int (*main_fn)(int, char**))
{
  if (!jz_core_init())
    return 1;

  int retval = main_fn(argc, argv);
  jz_core_shutdown();

  return retval;
}

static bool
jz_load(const char* input, jz_program* program)
{
  *program = (jz_program){0};

  jz_token_array tokens;
  if (!jz_tokenize(&tokens, input)) {
    return false;
  }

  jz_arena arena = {0};
  jz_hir_program checked = {0};
  jz_ast_node* root = jz_parse(&arena, &tokens);
  bool ok = root && jz_check(&arena, root, program, &checked)
         && jz_compile(&checked, program);
  if (!ok) {
    jz_program_free(program);
  }

  jz_arena_free(&arena);
  jz_token_array_clear(&tokens);
  return ok;
}

bool
jz_vm_exec(jz_vm* vm, const char* input)
{
  jz_program program;
  if (!jz_load(input, &program)) {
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
jz_dump_bytecode(const char* input)
{
  jz_program program;
  if (!jz_load(input, &program)) {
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
  if (!jz_tokenize(&tokens, input)) {
    return false;
  }

  jz_arena arena = {0};
  jz_ast_node* program = jz_parse(&arena, &tokens);
  bool ok = program && jz_ast_json_write(stdout, program);

  jz_arena_free(&arena);
  jz_token_array_clear(&tokens);
  return ok;
}
