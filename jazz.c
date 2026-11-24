#include "jz.h"

static int
jazz_main(int argc, char* argv[])
{
  return 0;
}

int
main(int argc, char* argv[])
{
  return jz_main(argc, argv, jazz_main);
}

