#include "jz_vm.h"

#include "jz_log.h"
#include "jz_memory.h"
#include "jz_utf8.h"
#include "jz_value.h"
#include "jz_value_json.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define JZ_VM_STACK_SIZE ((size_t)1 << 20)
#define JZ_VM_FRAMES_MAX ((size_t)1 << 16)

typedef struct
{
  char* name;
  jz_external_fn fn;
  void* user;
} jz_external;

typedef struct
{
  const jz_function* function;
  const jz_instruction* pc;
  jz_value* base;
} jz_frame;

struct jz_vm
{
  jz_external* externals;
  size_t external_count;
  size_t external_capacity;

  jz_value* stack;
  jz_frame* frames;
  size_t frame_count;

  const jz_program* program;
  jz_value* globals;
  const jz_external** bindings;

  char error[512];
};

static bool
jz_vm_print(jz_vm* vm,
            const jz_value* args,
            size_t arg_count,
            jz_value* result,
            void* user)
{
  (void)vm;
  (void)arg_count;
  (void)result;
  (void)user;
  return jz_value_print(stdout, args[0]);
}

static bool
jz_vm_println(jz_vm* vm,
              const jz_value* args,
              size_t arg_count,
              jz_value* result,
              void* user)
{
  (void)vm;
  (void)arg_count;
  (void)result;
  (void)user;
  return jz_value_println(stdout, args[0]);
}

/* The checker declares JsonIndent, so the order of its members is known */
static bool
jz_vm_to_json(jz_vm* vm,
              const jz_value* args,
              size_t arg_count,
              jz_value* result,
              void* user)
{
  (void)vm;
  (void)arg_count;
  (void)user;
  jz_json_style style = JZ_JSON_COMPACT;
  if (args[1].tag == JZ_TAG_ENUM) {
    style = jz_value_enum_index(args[1]) == 0 ? JZ_JSON_TWO_SPACES
                                              : JZ_JSON_FOUR_SPACES;
  }

  return jz_value_json_string(args[0], style, result);
}

static bool
jz_vm_to_string(jz_vm* vm,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)vm;
  (void)arg_count;
  (void)user;
  return jz_value_to_string(args[0], result);
}

jz_vm*
jz_vm_new(void)
{
  jz_vm* vm = jz_calloc(1, sizeof(*vm));
  if (!vm) {
    return NULL;
  }

  /* Registers that were never used must not look like objects */
  vm->stack = jz_calloc(JZ_VM_STACK_SIZE, sizeof(*vm->stack));
  vm->frames = jz_malloc(JZ_VM_FRAMES_MAX * sizeof(*vm->frames));
  if (!vm->stack || !vm->frames
      || !jz_vm_register(vm, "print", jz_vm_print, NULL)
      || !jz_vm_register(vm, "println", jz_vm_println, NULL)
      || !jz_vm_register(vm, "any.toJson", jz_vm_to_json, NULL)
      || !jz_vm_register(vm, "any.toString", jz_vm_to_string, NULL)) {
    jz_vm_free(vm);
    return NULL;
  }

  return vm;
}

void
jz_vm_free(jz_vm* vm)
{
  if (!vm) {
    return;
  }

  for (size_t i = 0; i < vm->external_count; ++i) {
    jz_free(vm->externals[i].name);
  }
  if (vm->externals) {
    jz_free(vm->externals);
  }
  if (vm->stack) {
    jz_free(vm->stack);
  }
  if (vm->frames) {
    jz_free(vm->frames);
  }
  jz_free(vm);
}

static jz_external*
jz_vm_find_external(jz_vm* vm, const char* name)
{
  for (size_t i = 0; i < vm->external_count; ++i) {
    if (strcmp(vm->externals[i].name, name) == 0) {
      return &vm->externals[i];
    }
  }

  return NULL;
}

bool
jz_vm_register(jz_vm* vm, const char* name, jz_external_fn fn, void* user)
{
  /* The running program points to the current ones */
  if (vm->program) {
    return false;
  }

  jz_external* external = jz_vm_find_external(vm, name);
  if (external) {
    external->fn = fn;
    external->user = user;
    return true;
  }

  if (vm->external_count == vm->external_capacity) {
    size_t capacity = vm->external_capacity ? vm->external_capacity * 2 : 8;
    jz_external* externals =
      jz_realloc(vm->externals, capacity * sizeof(*externals));
    if (!externals) {
      return false;
    }
    vm->externals = externals;
    vm->external_capacity = capacity;
  }

  size_t size = strlen(name) + 1;
  char* copy = jz_malloc(size);
  if (!copy) {
    return false;
  }

  memcpy(copy, name, size);
  vm->externals[vm->external_count++] = (jz_external){copy, fn, user};
  return true;
}

void
jz_vm_error(jz_vm* vm, const char* fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  jz_utf8_format_args(vm->error, sizeof(vm->error), fmt, ap);
  va_end(ap);
}

const jz_program*
jz_vm_program(const jz_vm* vm)
{
  return vm->program;
}

static inline jz_value
jz_vm_bool(bool value)
{
  return (jz_value){.tag = JZ_TAG_BOOL, .boolean = value};
}

static inline jz_value
jz_vm_int(int32_t value)
{
  return (jz_value){.tag = JZ_TAG_INT, .i32 = value};
}

static inline jz_value
jz_vm_float(float value)
{
  return (jz_value){.tag = JZ_TAG_FLOAT, .f32 = value};
}

/* Integers wrap around, which is undefined for the signed operators of C */
static inline int32_t
jz_vm_add(int32_t a, int32_t b)
{
  return (int32_t)((uint32_t)a + (uint32_t)b);
}

static inline int32_t
jz_vm_sub(int32_t a, int32_t b)
{
  return (int32_t)((uint32_t)a - (uint32_t)b);
}

static inline int32_t
jz_vm_mul(int32_t a, int32_t b)
{
  return (int32_t)((uint32_t)a * (uint32_t)b);
}

static inline int32_t
jz_vm_float_to_int(float value)
{
  if (isnan(value)) {
    return 0;
  }
  if (value >= 2147483648.0f) {
    return INT32_MAX;
  }
  if (value <= -2147483648.0f) {
    return INT32_MIN;
  }
  return (int32_t)value;
}

static bool
jz_vm_call_external(jz_vm* vm, const jz_function* function, jz_value* base)
{
  const jz_external* external =
    vm->bindings[function - vm->program->functions];
  if (!external) {
    jz_vm_error(vm, "The external function `%s` is not registered",
                function->name);
    return false;
  }

  jz_value result = {.tag = JZ_TAG_NULL};
  vm->error[0] = 0;
  bool ok =
    external->fn(vm, base, function->param_count, &result, external->user);
  if (!ok) {
    if (!vm->error[0]) {
      jz_vm_error(vm, "The external function `%s` failed", function->name);
    }
  } else if (!jz_value_fits(result, function->type->function.result)) {
    char expected[128];
    jz_type_format(function->type->function.result, expected,
                   sizeof(expected));
    jz_vm_error(vm, "The external function `%s` didn't return %s",
                function->name, expected);
    ok = false;
  }

  if (!ok) {
    jz_value_clear(&result);
    return false;
  }

  for (size_t i = 0; i < function->param_count; ++i) {
    jz_value_clear(&base[i]);
  }
  base[0] = result;
  return true;
}

static bool
jz_vm_push_frame(jz_vm* vm, const jz_function* function, jz_value* base)
{
  size_t left = JZ_VM_STACK_SIZE - (size_t)(base - vm->stack);
  if (vm->frame_count == JZ_VM_FRAMES_MAX || function->register_count > left) {
    jz_vm_error(vm, "Stack overflow");
    return false;
  }

  vm->frames[vm->frame_count++] = (jz_frame){
    .function = function,
    .pc = function->code,
    .base = base,
  };
  return true;
}

/* On failure the frames stay as they are, for the report and the cleanup */
static bool
jz_vm_loop(jz_vm* vm)
{
  jz_frame* frame = &vm->frames[vm->frame_count - 1];
  const jz_instruction* pc = frame->pc;
  jz_value* regs = frame->base;

#define A         regs[jz_decode_a(code)]
#define B         regs[jz_decode_b(code)]
#define C         regs[jz_decode_c(code)]
#define OUT_OF_MEMORY                 \
  do {                                \
    jz_vm_error(vm, "Out of memory"); \
    goto fail;                        \
  } while (0)

  for (;;) {
    const jz_instruction code = *pc++;
    switch (jz_decode_op(code)) {
      case JZ_OP_MOVE:
        A = jz_value_take(&B);
        break;
      case JZ_OP_COPY:
        A = jz_value_copy(B);
        break;
      case JZ_OP_CLEAR:
        jz_value_clear(&A);
        break;
      case JZ_OP_LOAD_NULL:
        A = (jz_value){.tag = JZ_TAG_NULL};
        break;
      case JZ_OP_LOAD_BOOL:
        A = jz_vm_bool(jz_decode_b(code) != 0);
        break;
      case JZ_OP_LOAD_INT:
        A = jz_vm_int(jz_decode_sbx(code));
        break;
      case JZ_OP_LOAD_CONST:
        A = jz_value_copy(frame->function->constants[jz_decode_bx(code)]);
        break;

      case JZ_OP_GET_GLOBAL: {
        jz_value value = vm->globals[jz_decode_bx(code)];
        if (value.tag == JZ_TAG_UNSET) {
          jz_vm_error(vm, "`%s` is used before its `let`",
                      vm->program->global_names[jz_decode_bx(code)]);
          goto fail;
        }
        A = jz_value_copy(value);
        break;
      }
      case JZ_OP_SET_GLOBAL:
        vm->globals[jz_decode_bx(code)] = jz_value_take(&A);
        break;

      case JZ_OP_ADD_I32:
        A = jz_vm_int(jz_vm_add(B.i32, C.i32));
        break;
      case JZ_OP_SUB_I32:
        A = jz_vm_int(jz_vm_sub(B.i32, C.i32));
        break;
      case JZ_OP_MUL_I32:
        A = jz_vm_int(jz_vm_mul(B.i32, C.i32));
        break;
      case JZ_OP_DIV_I32:
      case JZ_OP_MOD_I32: {
        int32_t lhs = B.i32;
        int32_t rhs = C.i32;
        bool is_div = jz_decode_op(code) == JZ_OP_DIV_I32;
        if (rhs == 0) {
          jz_vm_error(vm, "Division by zero");
          goto fail;
        }
        if (rhs == -1) { /* INT32_MIN / -1 overflows */
          A = jz_vm_int(is_div ? jz_vm_sub(0, lhs) : 0);
        } else {
          A = jz_vm_int(is_div ? lhs / rhs : lhs % rhs);
        }
        break;
      }

      case JZ_OP_ADD_F32:
        A = jz_vm_float(B.f32 + C.f32);
        break;
      case JZ_OP_SUB_F32:
        A = jz_vm_float(B.f32 - C.f32);
        break;
      case JZ_OP_MUL_F32:
        A = jz_vm_float(B.f32 * C.f32);
        break;
      case JZ_OP_DIV_F32:
        A = jz_vm_float(B.f32 / C.f32);
        break;
      case JZ_OP_MOD_F32:
        A = jz_vm_float(fmodf(B.f32, C.f32));
        break;

      case JZ_OP_ADD_STRING:
        if (!jz_string_concat(B, C, &A)) {
          OUT_OF_MEMORY;
        }
        break;

      case JZ_OP_EQ_I32:
        A = jz_vm_bool(B.i32 == C.i32);
        break;
      case JZ_OP_LT_I32:
        A = jz_vm_bool(B.i32 < C.i32);
        break;
      case JZ_OP_LE_I32:
        A = jz_vm_bool(B.i32 <= C.i32);
        break;
      case JZ_OP_EQ_F32:
        A = jz_vm_bool(B.f32 == C.f32);
        break;
      case JZ_OP_LT_F32:
        A = jz_vm_bool(B.f32 < C.f32);
        break;
      case JZ_OP_LE_F32:
        A = jz_vm_bool(B.f32 <= C.f32);
        break;
      case JZ_OP_EQ: {
        bool equal;
        if (!jz_value_equal(B, C, &equal)) {
          jz_vm_error(vm, "The values are nested too deeply to compare");
          goto fail;
        }
        A = jz_vm_bool(equal);
        break;
      }

      case JZ_OP_NEG_I32:
        A = jz_vm_int(jz_vm_sub(0, B.i32));
        break;
      case JZ_OP_NEG_F32:
        A = jz_vm_float(-B.f32);
        break;
      case JZ_OP_NOT:
        A = jz_vm_bool(!B.boolean);
        break;
      case JZ_OP_I32_TO_F32:
        A = jz_vm_float((float)B.i32);
        break;
      case JZ_OP_F32_TO_I32:
        A = jz_vm_int(jz_vm_float_to_int(B.f32));
        break;

      case JZ_OP_JUMP:
        pc += jz_decode_sbx(code);
        break;
      case JZ_OP_JUMP_FALSE:
        if (!A.boolean) {
          pc += jz_decode_sbx(code);
        }
        break;
      case JZ_OP_JUMP_TRUE:
        if (A.boolean) {
          pc += jz_decode_sbx(code);
        }
        break;
      case JZ_OP_JUMP_VALUE:
        if (A.tag != JZ_TAG_NULL) {
          pc += jz_decode_sbx(code);
        }
        break;
      case JZ_OP_NEXT: {
        jz_value* loop = &A;
        const jz_array_object* array = jz_value_array(loop[0]);
        if ((size_t)loop[1].i32 == array->count) {
          pc += jz_decode_sbx(code);
        } else {
          loop[2] = jz_value_copy(array->items[loop[1].i32++]);
        }
        break;
      }

      case JZ_OP_GET_FIELD:
        A = jz_value_copy(jz_value_struct(B)->fields[jz_decode_c(code)]);
        break;
      case JZ_OP_SET_FIELD: {
        if (!jz_struct_make_unique(&A)) {
          OUT_OF_MEMORY;
        }
        jz_value* field = &jz_value_struct(A)->fields[jz_decode_b(code)];
        jz_value_clear(field);
        *field = jz_value_take(&C);
        break;
      }
      case JZ_OP_TAKE_FIELD:
        if (!jz_struct_make_unique(&B)) {
          OUT_OF_MEMORY;
        }
        A = jz_value_take(&jz_value_struct(B)->fields[jz_decode_c(code)]);
        break;
      case JZ_OP_GET_ITEM: {
        const jz_array_object* array = jz_value_array(B);
        int32_t index = C.i32;
        if (index < 0 || (size_t)index >= array->count) {
          jz_vm_error(vm, "The index %d is out of range, the array has %zu "
                          "item%s",
                      index, array->count, array->count == 1 ? "" : "s");
          goto fail;
        }
        A = jz_value_copy(array->items[index]);
        break;
      }
      case JZ_OP_GET_KEY: {
        const jz_value* value = jz_dict_get(B, C);
        A = value ? jz_value_copy(*value) : (jz_value){.tag = JZ_TAG_NULL};
        break;
      }

      case JZ_OP_NEW_STRUCT:
        if (!jz_struct_new(vm->program->structs[jz_decode_bx(code)], &A)) {
          OUT_OF_MEMORY;
        }
        break;
      case JZ_OP_NEW_ARRAY:
        if (!jz_array_new(jz_decode_bx(code), &A)) {
          OUT_OF_MEMORY;
        }
        break;
      case JZ_OP_APPEND:
        if (!jz_array_append(&A, B)) {
          OUT_OF_MEMORY;
        }
        jz_value_take(&B);
        break;
      case JZ_OP_EXTEND:
        if (!jz_array_extend(&A, B)) {
          OUT_OF_MEMORY;
        }
        break;
      case JZ_OP_NEW_DICT:
        if (!jz_dict_new(&A)) {
          OUT_OF_MEMORY;
        }
        break;
      case JZ_OP_SET_KEY:
        if (!jz_dict_set(&A, B, C)) {
          OUT_OF_MEMORY;
        }
        jz_value_take(&B);
        jz_value_take(&C);
        break;
      case JZ_OP_EXTEND_DICT:
        if (!jz_dict_extend(&A, B)) {
          OUT_OF_MEMORY;
        }
        break;

      case JZ_OP_CALL:
      case JZ_OP_CALL_VALUE: {
        const jz_function* function =
          jz_decode_op(code) == JZ_OP_CALL
            ? &vm->program->functions[jz_decode_bx(code)]
            : jz_value_pointer(B);
        jz_value* base = &A;
        if (function->external) {
          if (!jz_vm_call_external(vm, function, base)) {
            goto fail;
          }
          break;
        }

        frame->pc = pc;
        if (!jz_vm_push_frame(vm, function, base)) {
          goto fail;
        }
        ++frame;
        pc = frame->pc;
        regs = base;
        break;
      }
      case JZ_OP_RETURN:
      case JZ_OP_RETURN_VOID: {
        jz_value result = {.tag = JZ_TAG_NULL};
        if (jz_decode_op(code) == JZ_OP_RETURN) {
          result = jz_value_take(&A);
        }
        if (frame->function->owns_objects) {
          for (size_t i = 0; i < frame->function->register_count; ++i) {
            jz_value_clear(&regs[i]);
          }
        }
        regs[0] = result;
        if (--vm->frame_count == 0) {
          return true;
        }
        --frame;
        pc = frame->pc;
        regs = frame->base;
        break;
      }
    }
  }

fail:
  frame->pc = pc;
  return false;

#undef A
#undef B
#undef C
#undef OUT_OF_MEMORY
}

static void
jz_vm_report(const jz_vm* vm)
{
  const jz_frame* frame = &vm->frames[vm->frame_count - 1];
  const jz_function* function = frame->function;
  fflush(stdout);
  jz_log(JZ_LOG_ERR, "Runtime error at line %u%s%s in `%s`: %s",
         function->lines[frame->pc - function->code - 1],
         function->file ? " of " : "", function->file ? function->file : "",
         function->name, vm->error);
}

bool
jz_vm_run(jz_vm* vm, const jz_program* program)
{
  if (vm->program) {
    jz_log(JZ_LOG_ERR, "The virtual machine is already running a program");
    return false;
  }

  vm->globals = jz_calloc(program->global_count + 1, sizeof(*vm->globals));
  vm->bindings = jz_calloc(program->function_count, sizeof(*vm->bindings));
  bool ok = vm->globals && vm->bindings;
  if (!ok) {
    jz_log(JZ_LOG_ERR, "Out of memory");
  } else {
    for (size_t i = 0; i < program->function_count; ++i) {
      if (program->functions[i].external) {
        vm->bindings[i] =
          jz_vm_find_external(vm, program->functions[i].name);
      }
    }

    vm->program = program;
    vm->frame_count = 0;
    ok = jz_vm_push_frame(vm, &program->functions[program->main], vm->stack)
      && jz_vm_loop(vm);
    if (!ok) {
      jz_vm_report(vm);
      const jz_frame* last = &vm->frames[vm->frame_count - 1];
      jz_value* end = last->base + last->function->register_count;
      for (jz_value* value = vm->stack; value < end; ++value) {
        jz_value_clear(value);
      }
    }
    for (size_t i = 0; i < program->global_count; ++i) {
      jz_value_clear(&vm->globals[i]);
    }
    jz_structs_trim();
    vm->program = NULL;
  }

  if (vm->globals) {
    jz_free(vm->globals);
    vm->globals = NULL;
  }
  if (vm->bindings) {
    jz_free(vm->bindings);
    vm->bindings = NULL;
  }
  return ok;
}
