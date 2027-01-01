#include "jz.h"

bool
half(jz_script* script, const jz_value* args, size_t arg_count,
     jz_value* result, void* user)
{
  (void)user;
  int32_t n;
  if (arg_count != 1 || !jz_get_int(args[0], &n)) {
    return false;
  }
  if (n % 2 != 0) {
    jz_script_error(script, "%d is odd", (int)n);
    return false;
  }

  *result = jz_int(n / 2);
  return true;
}
