#include "jz.h"

#include "jz_arena.h"
#include "jz_ast_json.h"
#include "jz_lexer.h"
#include "jz_memory.h"
#include "jz_parser.h"
#include "jz_token.h"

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

bool
jz_exec(const char* input)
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
