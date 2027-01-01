/* The tests build this for several packages. The name is what goes wrong */
#ifdef OTHER_VERSION
#include "jz_api.h"

#include <stdlib.h>

static const jz_api* api;

static bool
init(jz_vm* vm)
{
  (void)vm;
  abort();
}

#ifdef _WIN32
__declspec(dllexport)
#endif
const jz_package_export jz_package_info = {sizeof(jz_api) + 8, &api, init};
#else
#include "jz_package.h"

#include <stdlib.h>
#include <string.h>

#define TEXT_OF(name) #name
#define TEXT(name)    TEXT_OF(name)

static bool
next(jz_script* script, const jz_value* args, size_t arg_count,
     jz_value* result, void* user)
{
  (void)script;
  (void)args;
  (void)arg_count;
  int32_t* number = user;
  *result = jz_int(++*number);
  return true;
}

static bool
add(jz_vm* vm, const char* name)
{
  int32_t* number = calloc(1, sizeof(*number));
  if (!number || !jz_vm_register(vm, name, "() -> int", next, number, free)) {
    free(number);
    return false;
  }

  return true;
}

bool
jz_package_init(jz_vm* vm)
{
  const char* name = TEXT(NAME);
  if (strcmp(name, "ticket") == 0) {
    return add(vm, "ticket.next");
  }
  if (strcmp(name, "fails") == 0) {
    add(vm, "fails.one");
    jz_package_error(vm, "No %s device", "audio");
    return false;
  }
  if (strcmp(name, "fails_silently") == 0) {
    return false;
  }
  if (strcmp(name, "foreign_name") == 0) {
    return add(vm, "hello.add");
  }

  char full[64];
  snprintf(full, sizeof(full), "%s.one", name);
  return add(vm, full) && (strcmp(name, "twice") != 0 || add(vm, full));
}
#endif
