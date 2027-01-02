#include "jz_math.h"

#include "jz_util.h"

#include <math.h>
#include <stddef.h>

typedef struct
{
  const char* name;
  float (*one)(float x); /* One of them is NULL */
  float (*two)(float x, float y);
} jz_math_function;

static const jz_math_function jz_math_functions[] = {
  {"math.sqrt", sqrtf, NULL},   {"math.pow", NULL, powf},
  {"math.exp", expf, NULL},     {"math.log", logf, NULL},
  {"math.sin", sinf, NULL},     {"math.cos", cosf, NULL},
  {"math.tan", tanf, NULL},     {"math.atan2", NULL, atan2f},
  {"math.floor", floorf, NULL}, {"math.ceil", ceilf, NULL},
  {"math.round", roundf, NULL},
};

static bool
jz_math_call(jz_script* script,
             const jz_value* args,
             size_t arg_count,
             jz_value* result,
             void* user)
{
  (void)script;
  const jz_math_function* function = user;
  float x;
  float y = 0.0f;
  if (arg_count != (function->two ? 2 : 1) || !jz_get_float(args[0], &x)
      || (function->two && !jz_get_float(args[1], &y))) {
    return false;
  }

  *result = jz_float(function->two ? function->two(x, y) : function->one(x));
  return true;
}

static bool
jz_math_pi(jz_script* script,
           const jz_value* args,
           size_t arg_count,
           jz_value* result,
           void* user)
{
  (void)script;
  (void)args;
  (void)arg_count;
  (void)user;
  *result = jz_float(3.14159265358979f);
  return true;
}

static bool
jz_math_abs(jz_script* script,
            const jz_value* args,
            size_t arg_count,
            jz_value* result,
            void* user)
{
  (void)script;
  (void)user;
  int32_t i32;
  float f32;
  if (arg_count == 1 && jz_get_int(args[0], &i32)) {
    /* The lowest int has no positive one, so it stays, like with `-` */
    *result = jz_int(i32 < 0 ? (int32_t)(0u - (uint32_t)i32) : i32);
    return true;
  }
  if (arg_count != 1 || !jz_get_float(args[0], &f32)) {
    return false;
  }

  *result = jz_float(fabsf(f32));
  return true;
}

static bool
jz_math_pick(const jz_value* args, size_t arg_count, bool max, jz_value* result)
{
  int32_t a;
  int32_t b;
  float x;
  float y;
  if (arg_count != 2) {
    return false;
  }
  if (jz_get_int(args[0], &a) && jz_get_int(args[1], &b)) {
    *result = jz_int((a < b) == max ? b : a);
    return true;
  }
  if (!jz_get_float(args[0], &x) || !jz_get_float(args[1], &y)) {
    return false;
  }

  *result = jz_float(max ? fmaxf(x, y) : fminf(x, y));
  return true;
}

static bool
jz_math_min(jz_script* script,
            const jz_value* args,
            size_t arg_count,
            jz_value* result,
            void* user)
{
  (void)script;
  (void)user;
  return jz_math_pick(args, arg_count, false, result);
}

static bool
jz_math_max(jz_script* script,
            const jz_value* args,
            size_t arg_count,
            jz_value* result,
            void* user)
{
  (void)script;
  (void)user;
  return jz_math_pick(args, arg_count, true, result);
}

bool
jz_math_register(jz_vm* vm)
{
  for (size_t i = 0; i < jz_countof(jz_math_functions); ++i) {
    const jz_math_function* function = &jz_math_functions[i];
    if (!jz_vm_register(vm, function->name, NULL, jz_math_call,
                        (void*)function, NULL)) {
      return false;
    }
  }

  return jz_vm_register(vm, "math.pi", NULL, jz_math_pi, NULL, NULL)
      && jz_vm_register(vm, "math.abs", NULL, jz_math_abs, NULL, NULL)
      && jz_vm_register(vm, "math.min", NULL, jz_math_min, NULL, NULL)
      && jz_vm_register(vm, "math.max", NULL, jz_math_max, NULL, NULL);
}
