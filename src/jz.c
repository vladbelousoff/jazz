#include "jz.h"

#include "jz_lexer.h"
#include "jz_list.h"
#include "jz_log.h"
#include "jz_memory.h"
#include "jz_token.h"

static int
jz_core_init(void)
{
  int res = jz_memory_init();
  if (res)
    return res;

  return 0;
}

static void
jz_core_free(void)
{
  jz_memory_free();
}

int
jz_main(int argc, char** argv, int (*cb_main)(int, char**))
{
  int retval = jz_core_init();
  if (retval == 0) {
    retval = cb_main(argc, argv);
    jz_core_free();
  }

  return retval;
}

int
jz_exec(const char* input)
{
  jz_token_list tokens;
  if (!jz_tokenize(&tokens, input)) {
    return 0;
  }

  jz_list_entry* entry;
  jz_list_for_each(entry, &tokens.tokens) {
    jz_token* token = jz_container_of(entry, jz_token, link);
    char buffer[256];
    jz_log(JZ_LOG_INF, "%s",
           jz_token_sprintf(token, buffer, sizeof(buffer)));
  }

  jz_token_list_free(&tokens);
  return 1;
}

