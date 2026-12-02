#include "jz.h"

#include "jz_lexer.h"
#include "jz_list.h"
#include "jz_log.h"
#include "jz_memory.h"
#include "jz_token.h"
#include "jz_util.h"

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
  jz_token_list tokens;
  if (!jz_tokenize(&tokens, input)) {
    return false;
  }

  jz_list_entry* entry;
  jz_list_for_each(entry, &tokens.head) {
    jz_token* token = jz_container_of(entry, jz_token, link);
    char buffer[256];
    jz_log(JZ_LOG_INF, "%s",
           jz_token_format(token, buffer, sizeof(buffer)));
  }

  jz_token_list_clear(&tokens);
  return true;
}
