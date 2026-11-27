#include "jz.h"

#include "jz_memory.h"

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

