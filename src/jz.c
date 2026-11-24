#include "jz.h"

static int
jz_core_init(void)
{
  return 0;
}

static void
jz_core_free(void)
{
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

