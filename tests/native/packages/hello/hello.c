#include "jz_package.h"

bool
half(jz_script* script, const jz_value* args, size_t arg_count,
     jz_value* result, void* user);

static bool
add(jz_script* script, const jz_value* args, size_t arg_count,
    jz_value* result, void* user)
{
  (void)script;
  (void)user;
  int32_t a;
  int32_t b;
  if (arg_count != 2 || !jz_get_int(args[0], &a) || !jz_get_int(args[1], &b)) {
    return false;
  }

  *result = jz_int(a + b);
  return true;
}

bool
jz_package_init(jz_vm* vm)
{
  return jz_vm_register(vm, "hello.add", "(int, int) -> int", add, NULL, NULL)
      && jz_vm_register(vm, "hello.half", "(int) -> int", half, NULL, NULL);
}
