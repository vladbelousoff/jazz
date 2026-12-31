#include "jz_vm.h"

#include "jz_library.h"
#include "jz_log.h"
#include "jz_memory.h"
#include "jz_utf8.h"
#include "jz_value.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define JZ_VM_STACK_SIZE ((size_t)1 << 20)
#define JZ_VM_FRAMES_MAX ((size_t)1 << 16)

/* Nested calls from C into the script, which use the C stack */
#define JZ_VM_NESTED_MAX 200

typedef struct
{
  jz_id name;
  jz_external_fn fn;
  void* user;
} jz_external;

typedef struct
{
  const jz_function* function;
  const jz_instruction* pc;
  jz_value* base;
} jz_frame;

typedef struct
{
  const jz_function* function;
  jz_frame* frame; /* Of its caller */
  jz_value* top;   /* The first register after its arguments */
} jz_native_call;

struct jz_vm
{
  jz_external* externals;
  size_t external_count;
  size_t external_capacity;

  jz_value* stack;
  jz_frame* frames;
  size_t frame_count; /* Set by the innermost function that fails */
  size_t nested_count;

  jz_loader loader;

  const jz_program* program;
  jz_value* globals;
  const jz_external** bindings;
  jz_native_call native;

  char error[512];
};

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
  if (!vm->stack || !vm->frames || !jz_library_register(vm)) {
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
jz_vm_find_external(jz_vm* vm, jz_id name)
{
  for (size_t i = 0; i < vm->external_count; ++i) {
    if (vm->externals[i].name == name) {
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

  jz_id id = jz_id_of(name);
  jz_external* external = jz_vm_find_external(vm, id);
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

  vm->externals[vm->external_count++] = (jz_external){id, fn, user};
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

static jz_name
jz_vm_type_arg(const jz_vm* vm, size_t index)
{
  const jz_function* function = vm->native.function;
  return function && index < function->type_arg_count
         ? function->type_args[index]
         : (jz_name){0};
}

jz_id
jz_type_arg(const jz_vm* vm, size_t index)
{
  return jz_vm_type_arg(vm, index).id;
}

const char*
jz_type_arg_name(const jz_vm* vm, size_t index)
{
  return jz_vm_type_arg(vm, index).text;
}

const jz_program*
jz_vm_program(const jz_vm* vm)
{
  return vm->program;
}

void
jz_vm_set_loader(jz_vm* vm, jz_loader_fn loader, void* user)
{
  vm->loader = (jz_loader){loader, user};
}

jz_loader
jz_vm_loader(const jz_vm* vm)
{
  return vm->loader;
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
jz_vm_call_external(jz_vm* vm,
                    jz_frame* frame,
                    const jz_function* function,
                    jz_value* base)
{
  const jz_external* external =
    vm->bindings[function - vm->program->functions];
  if (!external) {
    jz_vm_error(vm, "The external function `%s` is not registered",
                function->host_name.text);
    return false;
  }

  jz_value result = {.tag = JZ_TAG_NULL};
  vm->error[0] = 0;
  jz_native_call outer = vm->native;
  vm->native = (jz_native_call){function, frame, base + function->param_count};
  bool ok =
    external->fn(vm, base, function->param_count, &result, external->user);
  vm->native = outer;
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

/* The function owns copies, because the closure can be called again */
static inline void
jz_vm_load_captures(const jz_closure_object* closure, jz_value* regs)
{
  for (size_t i = 0; i < closure->count; ++i) {
    regs[closure->function->param_count + i] =
      jz_value_copy(closure->captures[i]);
  }
}

static inline bool
jz_vm_has_room(const jz_vm* vm,
               const jz_frame* frame,
               const jz_function* function,
               const jz_value* base)
{
  return frame < vm->frames + JZ_VM_FRAMES_MAX
      && (ptrdiff_t)function->register_count
           <= vm->stack + JZ_VM_STACK_SIZE - base;
}

#if defined(__GNUC__) || defined(__clang__)
#define JZ_VM_THREADED 1
#else
#define JZ_VM_THREADED 0
#endif

/* On failure the frames stay as they are, for the report and the cleanup */
static bool
jz_vm_loop(jz_vm* vm, jz_frame* first)
{
#if JZ_VM_THREADED
  /* A jump per instruction is easier to predict than a shared one */
  static const void* const labels[] = {
#define X(name, layout) &&op_##name,
    JZ_OPCODES(X)
#undef X
  };
#define OP(name) op_##name:
#define NEXT                          \
  do {                                \
    code = *pc++;                     \
    goto* labels[jz_decode_op(code)]; \
  } while (0)
#else
#define OP(name) case JZ_OP_##name:
#define NEXT     goto next
#endif

#define A regs[jz_decode_a(code)]
#define B regs[jz_decode_b(code)]
#define C regs[jz_decode_c(code)]
#define FAIL(...)                 \
  do {                            \
    jz_vm_error(vm, __VA_ARGS__); \
    goto fail;                    \
  } while (0)
#define OUT_OF_MEMORY FAIL("Out of memory")

/* The next instruction is the jump, which this performs or skips */
#define TEST(condition)                     \
  do {                                      \
    if ((condition) == jz_decode_a(code)) { \
      pc += jz_decode_sbx(*pc);             \
    }                                       \
    ++pc;                                   \
    NEXT;                                   \
  } while (0)

  const jz_function* functions = vm->program->functions;
  jz_frame* frame = first;
  const jz_instruction* pc = frame->pc;
  jz_value* regs = frame->base;
  jz_instruction code;

  /* clang-format off */
#if JZ_VM_THREADED
  NEXT;
#else
next:
  code = *pc++;
  switch (jz_decode_op(code)) {
#endif

  OP(MOVE)
    A = jz_value_take(&B);
    NEXT;
  OP(COPY)
    A = jz_value_copy(B);
    NEXT;
  OP(CLEAR)
    jz_value_clear(&A);
    NEXT;
  OP(LOAD_NULL)
    A = (jz_value){.tag = JZ_TAG_NULL};
    NEXT;
  OP(LOAD_BOOL)
    A = jz_vm_bool(jz_decode_b(code) != 0);
    NEXT;
  OP(LOAD_INT)
    A = jz_vm_int(jz_decode_sbx(code));
    NEXT;
  OP(LOAD_CONST)
    A = jz_value_copy(frame->function->constants[jz_decode_bx(code)]);
    NEXT;

  OP(BORROW_CONST)
    A = jz_value_borrow(frame->function->constants[jz_decode_bx(code)]);
    NEXT;

  OP(GET_GLOBAL) {
    jz_value value = vm->globals[jz_decode_bx(code)];
    if (value.tag == JZ_TAG_UNSET) {
      goto unset;
    }
    A = jz_value_copy(value);
    NEXT;
  }
  OP(BORROW_GLOBAL) {
    jz_value value = vm->globals[jz_decode_bx(code)];
    if (value.tag == JZ_TAG_UNSET) {
      goto unset;
    }
    A = jz_value_borrow(value);
    NEXT;
  }
  OP(SET_GLOBAL)
    vm->globals[jz_decode_bx(code)] = jz_value_take(&A);
    NEXT;
  OP(ASSIGN_GLOBAL) {
    jz_value* global = &vm->globals[jz_decode_bx(code)];
    if (global->tag == JZ_TAG_UNSET) {
      goto unset;
    }
    jz_value_clear(global);
    *global = jz_value_take(&A);
    NEXT;
  }
  OP(TAKE_GLOBAL) {
    jz_value* global = &vm->globals[jz_decode_bx(code)];
    if (global->tag == JZ_TAG_UNSET) {
      goto unset;
    }
    A = jz_value_take(global);
    NEXT;
  }

  OP(ADD_I32)
    A = jz_vm_int(jz_vm_add(B.i32, C.i32));
    NEXT;
  OP(SUB_I32)
    A = jz_vm_int(jz_vm_sub(B.i32, C.i32));
    NEXT;
  OP(MUL_I32)
    A = jz_vm_int(jz_vm_mul(B.i32, C.i32));
    NEXT;
  OP(DIV_I32) {
    int32_t rhs = C.i32;
    if (rhs == 0) {
      FAIL("Division by zero");
    }
    /* INT32_MIN / -1 overflows */
    A = jz_vm_int(rhs == -1 ? jz_vm_sub(0, B.i32) : B.i32 / rhs);
    NEXT;
  }
  OP(MOD_I32) {
    int32_t rhs = C.i32;
    if (rhs == 0) {
      FAIL("Division by zero");
    }
    A = jz_vm_int(rhs == -1 ? 0 : B.i32 % rhs);
    NEXT;
  }
  OP(ADD_INT)
    A = jz_vm_int(jz_vm_add(B.i32, jz_decode_sc(code)));
    NEXT;
  OP(MUL_INT)
    A = jz_vm_int(jz_vm_mul(B.i32, jz_decode_sc(code)));
    NEXT;
  OP(DIV_INT)
    A = jz_vm_int(B.i32 / jz_decode_sc(code));
    NEXT;
  OP(MOD_INT)
    A = jz_vm_int(B.i32 % jz_decode_sc(code));
    NEXT;

  OP(ADD_F32)
    A = jz_vm_float(B.f32 + C.f32);
    NEXT;
  OP(SUB_F32)
    A = jz_vm_float(B.f32 - C.f32);
    NEXT;
  OP(MUL_F32)
    A = jz_vm_float(B.f32 * C.f32);
    NEXT;
  OP(DIV_F32)
    A = jz_vm_float(B.f32 / C.f32);
    NEXT;
  OP(MOD_F32)
    A = jz_vm_float(fmodf(B.f32, C.f32));
    NEXT;
  OP(ADD_CONST)
    A = jz_vm_float(B.f32
                    + frame->function->constants[jz_decode_c(code)].f32);
    NEXT;
  OP(MUL_CONST)
    A = jz_vm_float(B.f32
                    * frame->function->constants[jz_decode_c(code)].f32);
    NEXT;

  OP(ADD_STRING)
    if (!jz_string_concat(B, C, &A)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  OP(APPEND_STRING)
    if (!jz_string_append(&A, B)) {
      OUT_OF_MEMORY;
    }
    NEXT;

  OP(EQ_I32)
    A = jz_vm_bool(B.i32 == C.i32);
    NEXT;
  OP(LT_I32)
    A = jz_vm_bool(B.i32 < C.i32);
    NEXT;
  OP(LE_I32)
    A = jz_vm_bool(B.i32 <= C.i32);
    NEXT;
  OP(EQ_F32)
    A = jz_vm_bool(B.f32 == C.f32);
    NEXT;
  OP(LT_F32)
    A = jz_vm_bool(B.f32 < C.f32);
    NEXT;
  OP(LE_F32)
    A = jz_vm_bool(B.f32 <= C.f32);
    NEXT;
  OP(EQ_STRING)
    A = jz_vm_bool(jz_string_equal(B, C));
    NEXT;
  OP(EQ_SAME)
    A = jz_vm_bool(jz_value_same(B, C));
    NEXT;
  OP(EQ) {
    bool equal;
    if (!jz_value_equal(B, C, &equal)) {
      FAIL("The values are nested too deeply to compare");
    }
    A = jz_vm_bool(equal);
    NEXT;
  }

  OP(NEG_I32)
    A = jz_vm_int(jz_vm_sub(0, B.i32));
    NEXT;
  OP(NEG_F32)
    A = jz_vm_float(-B.f32);
    NEXT;
  OP(NOT)
    A = jz_vm_bool(!B.boolean);
    NEXT;
  OP(I32_TO_F32)
    A = jz_vm_float((float)B.i32);
    NEXT;
  OP(F32_TO_I32)
    A = jz_vm_int(jz_vm_float_to_int(B.f32));
    NEXT;

  OP(JUMP)
    pc += jz_decode_sbx(code);
    NEXT;
  OP(JUMP_FALSE)
    if (!A.boolean) {
      pc += jz_decode_sbx(code);
    }
    NEXT;
  OP(JUMP_TRUE)
    if (A.boolean) {
      pc += jz_decode_sbx(code);
    }
    NEXT;
  OP(JUMP_VALUE)
    if (A.tag != JZ_TAG_NULL) {
      pc += jz_decode_sbx(code);
    }
    NEXT;

  OP(TEST_EQ_I32)
    TEST(B.i32 == C.i32);
  OP(TEST_LT_I32)
    TEST(B.i32 < C.i32);
  OP(TEST_LE_I32)
    TEST(B.i32 <= C.i32);
  OP(TEST_EQ_INT)
    TEST(B.i32 == jz_decode_sc(code));
  OP(TEST_LT_INT)
    TEST(B.i32 < jz_decode_sc(code));
  OP(TEST_LE_INT)
    TEST(B.i32 <= jz_decode_sc(code));
  OP(TEST_EQ_F32)
    TEST(B.f32 == C.f32);
  OP(TEST_LT_F32)
    TEST(B.f32 < C.f32);
  OP(TEST_LE_F32)
    TEST(B.f32 <= C.f32);

  OP(NEXT) {
    jz_value* loop = &A;
    const jz_array_object* array = jz_value_array(loop[0]);
    if ((size_t)loop[1].i32 == array->count) {
      pc += jz_decode_sbx(code);
    } else {
      loop[2] = jz_value_copy(array->items[loop[1].i32++]);
    }
    NEXT;
  }
  OP(LOOP) {
    jz_value* loop = &A;
    const jz_array_object* array = jz_value_array(loop[0]);
    if ((size_t)loop[1].i32 != array->count) {
      loop[2] = jz_value_copy(array->items[loop[1].i32++]);
      pc += jz_decode_sbx(code);
    }
    NEXT;
  }

  OP(SWITCH)
    pc += A.tag == JZ_TAG_NULL ? jz_decode_bx(code) : jz_value_enum_index(A);
    pc += jz_decode_sbx(*pc) + 1;
    NEXT;

  OP(GET_FIELD)
    A = jz_value_copy(jz_value_struct(B)->fields[jz_decode_c(code)]);
    NEXT;
  OP(BORROW_FIELD)
    A = jz_value_borrow(jz_value_struct(B)->fields[jz_decode_c(code)]);
    NEXT;
  OP(SET_FIELD) {
    jz_struct_object* object = jz_value_struct(A);
    if (object->base.object.count > 1) {
      if (!jz_struct_make_unique(&A)) {
        OUT_OF_MEMORY;
      }
      object = jz_value_struct(A);
    }
    jz_value* field = &object->fields[jz_decode_b(code)];
    jz_value_clear(field);
    *field = jz_value_take(&C);
    NEXT;
  }
  OP(TAKE_FIELD)
    if (!jz_struct_make_unique(&B)) {
      OUT_OF_MEMORY;
    }
    A = jz_value_take(&jz_value_struct(B)->fields[jz_decode_c(code)]);
    NEXT;
  OP(GET_ITEM) {
    const jz_array_object* array = jz_value_array(B);
    int32_t index = C.i32;
    if (index < 0 || (size_t)index >= array->count) {
      goto out_of_range;
    }
    A = jz_value_copy(array->items[index]);
    NEXT;
  }
  OP(BORROW_ITEM) {
    const jz_array_object* array = jz_value_array(B);
    int32_t index = C.i32;
    if (index < 0 || (size_t)index >= array->count) {
      goto out_of_range;
    }
    A = jz_value_borrow(array->items[index]);
    NEXT;
  }
  OP(GET_CHAR) {
    int32_t index = C.i32;
    if (index < 0 || (size_t)index >= jz_string_count(B)) {
      goto out_of_string;
    }
    jz_value character;
    if (!jz_string_char(B, (size_t)index, &character)) {
      OUT_OF_MEMORY;
    }
    A = character;
    NEXT;
  }
  OP(GET_KEY) {
    const jz_value* value = jz_dict_get(B, C);
    A = value ? jz_value_copy(*value) : (jz_value){.tag = JZ_TAG_NULL};
    NEXT;
  }

  OP(GET_CONST_KEY) {
    const jz_value* value =
      jz_dict_get(B, frame->function->constants[jz_decode_c(code)]);
    A = value ? jz_value_copy(*value) : (jz_value){.tag = JZ_TAG_NULL};
    NEXT;
  }

  OP(NEW_STRUCT)
    if (!jz_struct_new(vm->program->structs[jz_decode_bx(code)], &A)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  OP(MAKE_STRUCT) {
    jz_value* fields = &A + 1;
    if (!jz_struct_make(vm->program->structs[jz_decode_bx(code)], fields,
                        &A)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  }
  OP(MAKE_VARIANT) {
    jz_value* values = &A + 1;
    const jz_enum_member* member =
      jz_value_enum(frame->function->constants[jz_decode_bx(code)]);
    if (!jz_variant_make(member, values, &A)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  }
  OP(UNPACK) {
    jz_value* values = &A + 1;
    jz_variant_unpack(&A, values);
    NEXT;
  }
  OP(NEW_ARRAY)
    if (!jz_array_new(jz_decode_bx(code), &A)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  OP(APPEND) {
    jz_array_object* array = jz_value_array(A);
    if (array->object.count == 1 && array->count < array->capacity) {
      array->items[array->count++] = jz_value_take(&B);
      NEXT;
    }
    if (!jz_array_append(&A, B)) {
      OUT_OF_MEMORY;
    }
    jz_value_take(&B);
    NEXT;
  }
  OP(EXTEND)
    if (!jz_array_extend(&A, B)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  OP(NEW_DICT)
    if (!jz_dict_new(&A)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  OP(SET_KEY)
    if (!jz_dict_set(&A, B, C)) {
      OUT_OF_MEMORY;
    }
    jz_value_take(&B);
    jz_value_take(&C);
    NEXT;
  OP(EXTEND_DICT)
    if (!jz_dict_extend(&A, B)) {
      OUT_OF_MEMORY;
    }
    NEXT;

  OP(CLOSURE) {
    jz_value* captures = &A + 1;
    if (!jz_closure_new(&functions[jz_decode_bx(code)], captures, &A)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  }

  {
    const jz_function* function;
    jz_value* base;
  OP(CALL)
    function = &functions[jz_decode_bx(code)];
    base = &A;
  call:
    frame->pc = pc;
    if (!jz_vm_has_room(vm, frame + 1, function, base)) {
      FAIL("Stack overflow");
    }
    ++frame;
    frame->function = function;
    frame->base = base;
    pc = function->code;
    regs = base;
    NEXT;
  OP(CALL_VALUE)
    base = &A;
    if (B.tag == JZ_TAG_CLOSURE) {
      const jz_closure_object* closure = jz_value_closure(B);
      function = closure->function;
      if (jz_vm_has_room(vm, frame + 1, function, base)) {
        jz_vm_load_captures(closure, base);
      }
      goto call;
    }
    function = jz_value_pointer(B);
    if (!function->external) {
      goto call;
    }
    if (!jz_vm_call_external(vm, frame, function, base)) {
      goto fail;
    }
    NEXT;
  OP(TAIL_CALL)
    function = &functions[jz_decode_bx(code)];
    base = &A;
  tail_call:
    if (!jz_vm_has_room(vm, frame, function, regs)) {
      FAIL("Stack overflow");
    }
    for (size_t i = 0; i < function->param_count; ++i) {
      regs[i] = jz_value_take(&base[i]);
    }
    frame->function = function;
    pc = function->code;
    NEXT;
  OP(TAIL_CALL_VALUE)
    base = &A;
    if (B.tag == JZ_TAG_CLOSURE) {
      const jz_closure_object* closure = jz_value_closure(B);
      function = closure->function;
      if (!jz_vm_has_room(vm, frame, function, regs)) {
        FAIL("Stack overflow");
      }
      /* The arguments can overwrite the register of the closure */
      jz_value callee = jz_value_take(&B);
      for (size_t i = 0; i < function->param_count; ++i) {
        regs[i] = jz_value_take(&base[i]);
      }
      jz_vm_load_captures(closure, regs);
      jz_value_clear(&callee);
      frame->function = function;
      pc = function->code;
      NEXT;
    }
    function = jz_value_pointer(B);
    if (!function->external) {
      goto tail_call;
    }
    if (!jz_vm_call_external(vm, frame, function, base)) {
      goto fail;
    }
    NEXT;
  }
  OP(CALL_EXTERNAL)
    if (!jz_vm_call_external(vm, frame, &functions[jz_decode_bx(code)], &A)) {
      goto fail;
    }
    NEXT;
  OP(RETURN)
    regs[0] = jz_value_take(&A);
    goto leave;
  OP(RETURN_VOID)
    regs[0] = (jz_value){.tag = JZ_TAG_NULL};
  leave:
    if (frame == first) {
      return true;
    }
    --frame;
    pc = frame->pc;
    regs = frame->base;
    NEXT;

#if !JZ_VM_THREADED
  }
#endif

unset:
  jz_vm_error(vm, "`%s` is used before its `let`",
              vm->program->global_names[jz_decode_bx(code)]);
  goto fail;

out_of_range: {
  size_t count = jz_value_array(B)->count;
  jz_vm_error(vm, "The index %d is out of range, the array has %zu item%s",
              C.i32, count, count == 1 ? "" : "s");
  goto fail;
}

out_of_string: {
  size_t count = jz_string_count(B);
  jz_vm_error(vm,
              "The index %d is out of range, the string has %zu character%s",
              C.i32, count, count == 1 ? "" : "s");
}

fail:
  frame->pc = pc;
  if (vm->frame_count == 0) {
    vm->frame_count = (size_t)(frame - vm->frames) + 1;
  }
  return false;
/* clang-format on */

#undef OP
#undef NEXT
#undef A
#undef B
#undef C
#undef FAIL
#undef OUT_OF_MEMORY
#undef TEST
}

bool
jz_vm_call(jz_vm* vm,
           jz_value callee,
           jz_value* args,
           size_t arg_count,
           jz_value* out)
{
  const jz_function* function = jz_value_function(callee);
  jz_frame* frame = vm->native.frame + 1;
  jz_value* base = vm->native.top;
  bool has_room = vm->nested_count < JZ_VM_NESTED_MAX
               && jz_vm_has_room(vm, frame, function, base);
  if (!has_room || function->external) {
    bool ok = has_room;
    if (!ok) {
      jz_vm_error(vm, "Stack overflow");
    } else {
      memcpy(base, args, arg_count * sizeof(*args));
      ok = jz_vm_call_external(vm, vm->native.frame, function, base);
      args = base;
    }
    for (size_t i = 0; i < arg_count && !ok; ++i) {
      jz_value_clear(&args[i]);
    }
    if (ok) {
      *out = jz_value_take(&base[0]);
    }
    return ok;
  }

  memcpy(base, args, arg_count * sizeof(*args));
  if (callee.tag == JZ_TAG_CLOSURE) {
    jz_vm_load_captures(jz_value_closure(callee), base);
  }

  *frame = (jz_frame){function, function->code, base};
  ++vm->nested_count;
  bool ok = jz_vm_loop(vm, frame);
  --vm->nested_count;
  if (ok) {
    *out = jz_value_take(&base[0]);
  }
  return ok;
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
          jz_vm_find_external(vm, program->functions[i].host_name.id);
      }
    }

    vm->program = program;
    vm->frame_count = 0;
    const jz_function* main = &program->functions[program->main];
    vm->frames[0] = (jz_frame){main, main->code, vm->stack};
    ok = jz_vm_loop(vm, vm->frames);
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
