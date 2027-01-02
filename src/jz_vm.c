#include "jz_vm.h"

#include "jz_debug.h"
#include "jz_library.h"
#include "jz_native.h"
#include "jz_utf8.h"
#include "jz_util.h"
#include "jz_value.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The size of the first block, and how many registers there can be in total */
#ifndef JZ_VM_BLOCK_SIZE
#define JZ_VM_BLOCK_SIZE ((size_t)1 << 20)
#endif
#define JZ_VM_REGISTERS_MAX ((size_t)1 << 24)
#define JZ_VM_FRAMES_MAX    ((size_t)1 << 16)

/* Nested calls from C into the script, which use the C stack */
#define JZ_VM_NESTED_MAX 200

typedef struct
{
  jz_guard_fn fn;
  void* user;
  void (*release)(void* user);
  uint32_t steps;
  bool is_busy;
} jz_guard;

typedef struct jz_external
{
  char* name; /* NULL when it was replaced */
  char* type; /* NULL when the host didn't say */
  jz_external_fn fn;
  void* user;
  void (*release)(void* user);
  size_t use_count; /* By functions of loaded scripts */
  struct jz_external* next;
} jz_external;

/* The library of a package that registers its functions */
typedef struct
{
  const jz_manifest* manifest;
  jz_script* script;
  char error[512];
} jz_package_start;

typedef struct
{
  const jz_function* function;
  jz_frame* frame; /* Of its caller */
  jz_value* top;   /* The first register after its arguments */
} jz_native_call;

/*
 * The registers are in blocks. When one is full, the next call continues in
 * another. They never move, because there are pointers to registers, and stay
 * allocated until the end, so that later calls can use them again.
 */
typedef struct jz_block
{
  struct jz_block* previous;
  struct jz_block* next;
  size_t total; /* The registers in this block and in all before it */
  jz_value* end;
  jz_value* result; /* Where the caller in the block before this expects it */
  size_t result_width;
  jz_value registers[];
} jz_block;

struct jz_vm
{
  jz_external* externals;
  jz_script* scripts;

  jz_block* blocks;
  jz_block* block; /* The current one */
  jz_frame* frames;
  size_t frame_count; /* Set by the innermost function that fails */
  size_t nested_count;

  jz_loader loader;
  void (*release_loader)(void* user);
  jz_directory* packages;
  char* include;              /* NULL if it can't build packages */
  jz_package_start* starting; /* NULL unless a package starts */
  jz_reporter reporter;
  jz_guard guard;
  uint32_t steps; /* Until the guard is asked, and 0 is the most */

  jz_script* script; /* The running one */
  jz_value* globals;
  jz_native_call native;
  jz_value chars[128]; /* ASCII, each one is made when a script reads it */

  char error[512];
  bool was_reported; /* A call from the host failed, and reported the reason */
  jz_debugger* debugger;
};

/* Registers that were never used must not look like objects */
static jz_block*
jz_block_new(jz_block* previous, size_t size)
{
  size_t total = previous ? previous->total : 0;
  if (size > JZ_VM_REGISTERS_MAX - total) {
    return NULL;
  }

  jz_block* block =
    calloc(1, sizeof(jz_block) + size * sizeof(jz_value));
  if (block) {
    block->previous = previous;
    block->total = total + size;
    block->end = block->registers + size;
  }
  return block;
}

static void
jz_blocks_free(jz_block* block)
{
  while (block) {
    jz_block* next = block->next;
    free(block);
    block = next;
  }
}

jz_vm*
jz_vm_new(void)
{
  jz_vm* vm = calloc(1, sizeof(*vm));
  if (!vm) {
    return NULL;
  }

  vm->blocks = jz_block_new(NULL, JZ_VM_BLOCK_SIZE);
  vm->block = vm->blocks;
  vm->frames = malloc(JZ_VM_FRAMES_MAX * sizeof(*vm->frames));
  if (!vm->blocks || !vm->frames || !jz_library_register(vm)) {
    jz_vm_free(vm);
    return NULL;
  }

  return vm;
}

static void
jz_external_free(jz_external** list, jz_external* external)
{
  jz_external** link = list;
  while (*link != external) {
    link = &(*link)->next;
  }
  *link = external->next;

  if (external->release) {
    external->release(external->user);
  }
  free(external->name);
  free(external->type);
  free(external);
}

static void
jz_script_free_externals(jz_script* script)
{
  while (script->externals) {
    jz_external_free(&script->externals, script->externals);
  }
}

void
jz_vm_free(jz_vm* vm)
{
  if (!vm) {
    return;
  }

  jz_debugger_free(vm->debugger);
  for (jz_script* script = vm->scripts; script; script = script->next) {
    script->vm = NULL;
    jz_script_free_externals(script);
  }
  while (vm->externals) {
    jz_external_free(&vm->externals, vm->externals);
  }
  if (vm->release_loader) {
    vm->release_loader(vm->loader.user);
  }
  while (vm->packages) {
    jz_directory* next = vm->packages->next;
    free(vm->packages);
    vm->packages = next;
  }
  free(vm->include);
  if (vm->reporter.release) {
    vm->reporter.release(vm->reporter.user);
  }
  if (vm->guard.release) {
    vm->guard.release(vm->guard.user);
  }
  for (size_t i = 0; i < jz_countof(vm->chars); ++i) {
    jz_value_clear(&vm->chars[i]);
  }
  jz_blocks_free(vm->blocks);
  free(vm->frames);
  free(vm);
}

static jz_external*
jz_find_external(jz_external* external, const char* name)
{
  while (external && !(external->name && strcmp(external->name, name) == 0)) {
    external = external->next;
  }

  return external;
}

static char*
jz_vm_copy_text(const char* text)
{
  size_t size = strlen(text) + 1;
  char* copy = malloc(size);
  if (copy) {
    memcpy(copy, text, size);
  }
  return copy;
}

/* Returns NULL when out of memory */
static jz_external*
jz_external_add(jz_external** list, const char* name, const char* type)
{
  jz_external* external = malloc(sizeof(*external));
  char* name_copy = jz_vm_copy_text(name);
  char* type_copy = type ? jz_vm_copy_text(type) : NULL;
  if (!external || !name_copy || (type && !type_copy)) {
    free(external);
    free(name_copy);
    free(type_copy);
    return NULL;
  }

  *external = (jz_external){
    .name = name_copy,
    .type = type_copy,
    .next = *list,
  };
  *list = external;
  return external;
}

void
jz_package_error(jz_vm* vm, const char* fmt, ...)
{
  if (vm->starting) {
    va_list ap;
    va_start(ap, fmt);
    jz_utf8_format_args(vm->starting->error, sizeof(vm->starting->error), fmt,
                        ap);
    va_end(ap);
  }
}

/* Whether the name is like `hello.add` in the package `hello` */
static bool
jz_manifest_owns(const jz_manifest* manifest, const char* name)
{
  size_t length = strlen(manifest->name.text);
  return strncmp(name, manifest->name.text, length) == 0 && name[length] == '.';
}

static bool
jz_vm_register_package(jz_vm* vm,
                       const char* name,
                       const char* type,
                       jz_external_fn fn,
                       void* user,
                       void (*release)(void* user))
{
  const jz_package_start* start = vm->starting;
  const char* package = start->manifest->name.text;
  if (!jz_manifest_owns(start->manifest, name)) {
    const char* dot = strrchr(name, '.');
    jz_package_error(vm, "It can't register `%s`, only names like `%s.%s`",
                     name, package, dot ? dot + 1 : name);
    return false;
  }
  if (jz_find_external(start->script->externals, name)) {
    jz_package_error(vm, "It registers `%s` twice", name);
    return false;
  }

  jz_external* external =
    jz_external_add(&start->script->externals, name, type);
  if (!external) {
    jz_package_error(vm, "Out of memory");
    return false;
  }

  external->fn = fn;
  external->user = user;
  external->release = release;
  return true;
}

bool
jz_vm_register(jz_vm* vm,
               const char* name,
               const char* type,
               jz_external_fn fn,
               void* user,
               void (*release)(void* user))
{
  if (vm->starting) {
    return jz_vm_register_package(vm, name, type, fn, user, release);
  }

  jz_external* old = jz_find_external(vm->externals, name);
  jz_external* external = jz_external_add(&vm->externals, name, type);
  if (!external) {
    return false;
  }

  external->fn = fn;
  external->user = user;
  external->release = release;

  /* Scripts that are loaded still point to the old one */
  if (old && old->use_count > 0) {
    free(old->name);
    old->name = NULL;
  } else if (old) {
    jz_external_free(&vm->externals, old);
  }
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

/* Otherwise an error isn't the one of a function that the script called */
static bool
jz_vm_is_in_external(const jz_vm* vm)
{
  return vm && vm->native.function && !vm->reporter.is_busy
      && !vm->guard.is_busy;
}

/* For a call from the host that can't start. The machine can be NULL */
static void
jz_vm_fail_call(jz_vm* vm, const char* fmt, ...)
{
  char message[512];
  va_list ap;
  va_start(ap, fmt);
  jz_utf8_format_args(message, sizeof(message), fmt, ap);
  va_end(ap);

  jz_report_send(vm ? &vm->reporter : NULL,
                 (jz_report){.kind = JZ_REPORT_RUN, .message = message});
  if (jz_vm_is_in_external(vm)) {
    vm->was_reported = true;
  }
}

uint32_t
jz_frame_line(const jz_frame* frame)
{
  const jz_function* function = frame->function;
  return function->external ? function->line
                            : function->lines[frame->pc - function->code - 1];
}

static void
jz_vm_report(jz_vm* vm, const jz_frame* frame)
{
  jz_report report = {
    .kind = JZ_REPORT_RUN,
    .file = frame->function->file,
    .line = jz_frame_line(frame),
    .function = frame->function->name,
    .message = vm->error,
  };

  /* After a stack overflow there are far too many */
  jz_caller callers[10];
  report.callers = callers;
  while (frame-- > vm->frames) {
    const jz_function* function = frame->function;
    if (!function) {
      continue;
    }
    if (report.caller_count == jz_countof(callers)) {
      ++report.hidden_caller_count;
      continue;
    }
    callers[report.caller_count++] = (jz_caller){
      .file = function->file,
      .line = jz_frame_line(frame),
      .function = function->name,
    };
  }
  jz_report_send(&vm->reporter, report);
}

void
jz_script_error(jz_script* script, const char* fmt, ...)
{
  /* The message can contain the last one */
  char message[sizeof(script->vm->error)];
  va_list ap;
  va_start(ap, fmt);
  jz_utf8_format_args(message, sizeof(message), fmt, ap);
  va_end(ap);

  jz_vm* vm = script ? script->vm : NULL;
  if (jz_vm_is_in_external(vm)) {
    memcpy(vm->error, message, sizeof(message));
  } else {
    jz_vm_fail_call(vm, "%s", message);
  }
}

bool
jz_script_type_arg(const jz_script* script, size_t index, jz_name* out)
{
  const jz_vm* vm = script->vm;
  const jz_function* function = vm ? vm->native.function : NULL;
  if (!function || index >= function->type_arg_count) {
    return false;
  }

  *out = function->type_args[index];
  return true;
}

const jz_type*
jz_script_arg_type(const jz_script* script, size_t index)
{
  const jz_function* function = script->vm->native.function;
  return function && index < function->types.count
         ? function->types.items[index]
         : NULL;
}

void
jz_vm_set_loader(jz_vm* vm,
                 jz_loader_fn loader,
                 void* user,
                 void (*release)(void* user))
{
  jz_loader old = vm->loader;
  void (*release_old)(void* user) = vm->release_loader;
  vm->loader = (jz_loader){loader, user};
  vm->release_loader = release;
  if (release_old) {
    release_old(old.user);
  }
}

jz_loader
jz_vm_loader(const jz_vm* vm)
{
  return vm->loader;
}

bool
jz_vm_add_packages(jz_vm* vm, const char* directory)
{
  /* Also for a slash and the zero */
  size_t length = strlen(directory);
  jz_directory* added = malloc(sizeof(*added) + length + 2);
  if (!added) {
    return false;
  }

  memcpy(added->path, directory, length);
  if (length > 0 && *jz_path_basename(directory)) {
    added->path[length++] = '/';
  }
  added->path[length] = 0;
  added->next = NULL;

  jz_directory** last = &vm->packages;
  while (*last) {
    last = &(*last)->next;
  }
  *last = added;
  return true;
}

bool
jz_vm_build_packages(jz_vm* vm, const char* include)
{
  char* copy = jz_vm_copy_text(include);
  if (!copy) {
    return false;
  }

  free(vm->include);
  vm->include = copy;
  return true;
}

const jz_directory*
jz_vm_packages(const jz_vm* vm)
{
  return vm->packages;
}

void
jz_vm_set_reporter(jz_vm* vm,
                   jz_reporter_fn reporter,
                   void* user,
                   void (*release)(void* user))
{
  jz_reporter old = vm->reporter;
  vm->reporter = (jz_reporter){.fn = reporter, .user = user, .release = release};
  if (old.release) {
    old.release(old.user);
  }
}

void
jz_vm_set_guard(jz_vm* vm,
                uint32_t steps,
                jz_guard_fn guard,
                void* user,
                void (*release)(void* user))
{
  jz_guard old = vm->guard;
  vm->guard = (jz_guard){
    .fn = guard,
    .user = user,
    .release = release,
    .steps = guard && steps == 0 ? 1 : steps,
  };
  vm->steps = vm->guard.steps;
  if (old.release) {
    old.release(old.user);
  }
}

/* Otherwise the script has to stop */
static bool
jz_vm_ask_guard(jz_vm* vm)
{
  vm->steps = vm->guard.steps;
  if (!vm->guard.fn) {
    return true;
  }

  vm->guard.is_busy = true;
  bool goes_on = vm->guard.fn(vm->guard.user);
  vm->guard.is_busy = false;
  if (!goes_on) {
    jz_vm_error(vm, "The host stopped the script");
  }
  return goes_on;
}

jz_reporter*
jz_vm_reporter(jz_vm* vm)
{
  return &vm->reporter;
}

jz_script*
jz_vm_scripts(const jz_vm* vm)
{
  return vm->scripts;
}

const jz_value*
jz_vm_globals(const jz_vm* vm)
{
  return vm->globals;
}

jz_debugger*
jz_vm_debugger(const jz_vm* vm)
{
  return vm->debugger;
}

uint16_t
jz_vm_debug(jz_vm* vm, const char* address)
{
  uint16_t port;
  jz_debugger* debugger = jz_debugger_new(vm, address, &port);
  if (!debugger) {
    return 0;
  }

  jz_debugger_free(vm->debugger);
  vm->debugger = debugger;
  return port;
}

bool
jz_vm_wait_for_debugger(jz_vm* vm)
{
  return vm->debugger && jz_debugger_wait(vm->debugger);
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
  const jz_external* external = function->host;
  jz_value result = {.tag = JZ_TAG_NULL};
  vm->error[0] = 0;
  jz_native_call outer = vm->native;
  vm->native = (jz_native_call){function, frame, base + function->param_count};
  bool ok =
    external->fn(vm->script, base, function->param_count, &result, external->user);
  vm->native = outer;
  if (vm->debugger) {
    jz_debugger_hurry(vm->debugger);
  }
  if (!ok) {
    vm->was_reported = vm->was_reported && !vm->error[0];
    if (!vm->error[0] && !vm->was_reported) {
      jz_vm_error(vm, "The external function `%s` failed", function->name);
    }
    jz_value_clear(&result);
    return false;
  }

  vm->was_reported = false;
  if (vm->error[0]) {
    jz_vm_report(vm, frame); /* It went on, but nobody knows the reason yet */
    vm->error[0] = 0;
  }
  /* Only builtins start with a dot. The host can't replace those */
  if (function->host_name[0] != '.'
      && !jz_value_fits(result, function->type->function.result)) {
    char expected[128];
    jz_type_format(function->type->function.result, expected,
                   sizeof(expected));
    jz_vm_error(vm, "The external function `%s` didn't return %s",
                function->name, expected);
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
    regs[closure->function->param_registers + i] =
      jz_value_copy(closure->captures[i]);
  }
}

/*
 * Calls of a value don't know the function, so each argument is in a single
 * register. This spreads them, from the last one on to make room.
 */
static void
jz_vm_unbox_args(const jz_function* function, jz_value* regs)
{
  if (!function->has_flat_params) {
    return;
  }

  const jz_type_list types = function->type->function.params;
  size_t end = function->param_registers;
  for (size_t i = types.count; i > 0; --i) {
    jz_value arg = regs[i - 1];
    end -= jz_type_width(types.items[i - 1]);
    if (jz_type_is_flat(types.items[i - 1])) {
      jz_struct_unbox(arg, &regs[end]);
      jz_value_clear(&arg);
    } else {
      regs[end] = arg;
    }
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
           <= vm->block->end - base;
}

/*
 * Makes the next block the current one, and moves the arguments for a function
 * there. Returns its first register, or NULL if there can't be more registers.
 */
static jz_value*
jz_vm_next_block(jz_vm* vm,
                 const jz_function* function,
                 jz_value* args,
                 size_t arg_count)
{
  jz_block* block = vm->block;
  size_t needed = function->register_count;
  if (block->next
      && needed > (size_t)(block->next->end - block->next->registers)) {
    jz_blocks_free(block->next);
    block->next = NULL;
  }
  if (!block->next) {
    size_t size = JZ_VM_BLOCK_SIZE;
    block->next = jz_block_new(block, size > needed ? size : needed);
  }
  if (!block->next) {
    return NULL;
  }

  vm->block = block->next;
  for (size_t i = 0; i < arg_count; ++i) {
    vm->block->registers[i] = jz_value_take(&args[i]);
  }
  return vm->block->registers;
}

/*
 * For a call without enough room for the registers. An extra frame below the
 * one of the function brings the result back to `*base`, and then returns to
 * the block before. Moves `frame` and `base` to where the function goes.
 */
static bool
jz_vm_enter_block(jz_vm* vm,
                  jz_frame** frame,
                  const jz_function* function,
                  jz_value** base,
                  size_t arg_count,
                  bool boxes_result)
{
  static const jz_instruction leave = JZ_OP_LEAVE_BLOCK;
  if (*frame + 1 >= vm->frames + JZ_VM_FRAMES_MAX) {
    return false;
  }

  jz_value* registers = jz_vm_next_block(vm, function, *base, arg_count);
  if (!registers) {
    return false;
  }

  const jz_type* result = function->type->function.result;
  vm->block->result = *base;
  vm->block->result_width = boxes_result ? 1 : jz_type_width(result);
  **frame = (jz_frame){.pc = &leave, .base = registers};
  *frame += 1;
  *base = registers;
  return true;
}

/* Moves the arguments of a tail call to where the function goes */
static inline bool
jz_vm_move_tail_args(jz_vm* vm,
                     jz_frame** frame,
                     const jz_function* function,
                     jz_value** base,
                     jz_value* regs,
                     size_t arg_count)
{
  if (!jz_vm_has_room(vm, *frame, function, regs)) {
    bool boxes_result = (*frame)->boxes_result;
    if (!jz_vm_enter_block(vm, frame, function, base, arg_count,
                           boxes_result)) {
      return false;
    }
    vm->block->result = regs;
    return true;
  }

  for (size_t i = 0; i < arg_count; ++i) {
    regs[i] = jz_value_take(&(*base)[i]);
  }
  *base = regs;
  return true;
}

#if defined(__GNUC__) || defined(__clang__)
#define JZ_VM_THREADED 1
#define JZ_VM_COLD     __attribute__((cold, noinline))
#else
#define JZ_VM_THREADED 0
#define JZ_VM_COLD
#endif

static void
jz_vm_index_error(jz_vm* vm, int32_t index, size_t count)
{
  jz_vm_error(vm, "The index %d is out of range, the array has %zu item%s",
              index, count, count == 1 ? "" : "s");
}

/* Scripts often read one character after another, so the common ones are shared */
static bool
jz_vm_char(jz_vm* vm, jz_value string, size_t index, jz_value* out)
{
  const jz_string_object* text = jz_value_string(string);
  bool is_ascii = jz_string_count(string) == text->length;
  size_t code = is_ascii ? (unsigned char)text->data[index] : SIZE_MAX;
  if (code >= jz_countof(vm->chars)) {
    return jz_string_char(string, index, out);
  }

  jz_value* shared = &vm->chars[code];
  if (shared->tag != JZ_TAG_STRING && !jz_string_char(string, index, shared)) {
    return false;
  }
  *out = jz_value_copy(*shared);
  return true;
}

/* Returns false if the debugger stops the script */
static JZ_VM_COLD bool
jz_vm_visit(jz_vm* vm, jz_frame* frame, const jz_instruction* pc)
{
  frame->pc = pc;
  size_t count = (size_t)(frame - vm->frames) + 1;
  bool has_breakpoint = jz_decode_a(pc[-1]) != 0;
  if (jz_debugger_visit(vm->debugger, vm->frames, count, has_breakpoint)) {
    return true;
  }

  jz_vm_error(vm, "The debugger stopped the script");
  return false;
}

/* Remembers where the script failed, unless a function inside did it already */
static JZ_VM_COLD void
jz_vm_fail(jz_vm* vm, const jz_frame* frame)
{
  if (vm->frame_count > 0) {
    return;
  }

  vm->frame_count = (size_t)(frame - vm->frames) + 1;
  if (vm->debugger && !vm->was_reported) {
    jz_debugger_fail(vm->debugger, vm->frames, vm->frame_count, vm->error);
  }
}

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

/* Every loop and recursion has to get here, or the guard can't stop it */
#define STEP                                        \
  do {                                              \
    if (--vm->steps == 0 && !jz_vm_ask_guard(vm)) { \
      goto fail;                                    \
    }                                               \
  } while (0)
#define JUMP(offset)    \
  do {                  \
    if ((offset) < 0) { \
      STEP;             \
    }                   \
    pc += (offset);     \
  } while (0)

/* The next instruction is the jump, which this performs or skips */
#define TEST(condition)                     \
  do {                                      \
    if ((condition) == jz_decode_a(code)) { \
      JUMP(jz_decode_sbx(*pc));             \
    }                                       \
    ++pc;                                   \
    NEXT;                                   \
  } while (0)

  const jz_function* functions = vm->script->program.functions;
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
  OP(COPY_VALUES) {
    jz_value* to = &A;
    const jz_value* from = &B;
    for (int i = 0; i < jz_decode_sc(code); ++i) {
      to[i] = from[i];
    }
    NEXT;
  }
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

  OP(GET_GLOBAL)
    A = jz_value_copy(vm->globals[jz_decode_bx(code)]);
    NEXT;
  OP(BORROW_GLOBAL)
    A = jz_value_borrow(vm->globals[jz_decode_bx(code)]);
    NEXT;
  OP(SET_GLOBAL)
    vm->globals[jz_decode_bx(code)] = jz_value_take(&A);
    NEXT;
  OP(ASSIGN_GLOBAL) {
    jz_value* global = &vm->globals[jz_decode_bx(code)];
    jz_value_clear(global);
    *global = jz_value_take(&A);
    NEXT;
  }
  OP(TAKE_GLOBAL)
    A = jz_value_take(&vm->globals[jz_decode_bx(code)]);
    NEXT;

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
  OP(LT_STRING)
    A = jz_vm_bool(jz_string_compare(B, C) < 0);
    NEXT;
  OP(LE_STRING)
    A = jz_vm_bool(jz_string_compare(B, C) <= 0);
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

  OP(IS_NULL)
    A = jz_vm_bool(B.tag == JZ_TAG_NULL);
    NEXT;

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
    JUMP(jz_decode_sbx(code));
    NEXT;
  OP(JUMP_FALSE)
    if (!A.boolean) {
      JUMP(jz_decode_sbx(code));
    }
    NEXT;
  OP(JUMP_TRUE)
    if (A.boolean) {
      JUMP(jz_decode_sbx(code));
    }
    NEXT;
  OP(JUMP_VALUE)
    if (A.tag != JZ_TAG_NULL) {
      JUMP(jz_decode_sbx(code));
    }
    NEXT;

  OP(JUMP_NULL)
    if (A.tag == JZ_TAG_NULL) {
      JUMP(jz_decode_sbx(code));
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
  OP(TEST_SAME)
    TEST(jz_value_same(B, C));
  OP(TEST_EQ_STRING)
    TEST(jz_string_equal(B, C));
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
      STEP;
      loop[2] = jz_value_copy(array->items[loop[1].i32++]);
      pc += jz_decode_sbx(code);
    }
    NEXT;
  }

  OP(NEXT_ENTRY) {
    jz_value* loop = &A;
    const jz_dict_object* dict = jz_value_dict(loop[0]);
    if ((size_t)loop[1].i32 == dict->count) {
      pc += jz_decode_sbx(code);
    } else {
      const jz_dict_entry* entry = &dict->entries[loop[1].i32++];
      loop[2] = jz_value_copy(entry->value);
      loop[3] = jz_value_copy(entry->key);
    }
    NEXT;
  }
  OP(LOOP_ENTRY) {
    jz_value* loop = &A;
    const jz_dict_object* dict = jz_value_dict(loop[0]);
    if ((size_t)loop[1].i32 != dict->count) {
      STEP;
      const jz_dict_entry* entry = &dict->entries[loop[1].i32++];
      loop[2] = jz_value_copy(entry->value);
      loop[3] = jz_value_copy(entry->key);
      pc += jz_decode_sbx(code);
    }
    NEXT;
  }

  OP(NEXT_INT) {
    jz_value* loop = &A;
    if (loop[0].i32 >= loop[1].i32) {
      pc += jz_decode_sbx(code);
    } else {
      loop[2] = jz_vm_int(loop[0].i32++);
    }
    NEXT;
  }
  OP(LOOP_INT) {
    jz_value* loop = &A;
    if (loop[0].i32 < loop[1].i32) {
      STEP;
      loop[2] = jz_vm_int(loop[0].i32++);
      pc += jz_decode_sbx(code);
    }
    NEXT;
  }

  OP(NEXT_VALUE) {
    jz_value* loop = &A;
    if (loop[0].i32 == jz_decode_sc(code)) {
      pc += jz_decode_sbx(*pc);
    } else {
      loop[1] = (&B)[loop[0].i32++];
    }
    ++pc;
    NEXT;
  }
  OP(LOOP_VALUE) {
    jz_value* loop = &A;
    if (loop[0].i32 != jz_decode_sc(code)) {
      STEP;
      loop[1] = (&B)[loop[0].i32++];
      pc += jz_decode_sbx(*pc);
    }
    ++pc;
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
  OP(CHECK_INDEX)
    if (A.i32 < 0 || (uint32_t)A.i32 >= jz_decode_bx(code)) {
      jz_vm_index_error(vm, A.i32, jz_decode_bx(code));
      goto fail;
    }
    NEXT;
  OP(GET_VALUE)
    A = (&B)[C.i32];
    NEXT;
  OP(GET_CHAR) {
    int32_t index = C.i32;
    if (index < 0 || (size_t)index >= jz_string_count(B)) {
      goto out_of_string;
    }
    jz_value character;
    if (!jz_vm_char(vm, B, (size_t)index, &character)) {
      OUT_OF_MEMORY;
    }
    A = character;
    NEXT;
  }
  OP(LENGTH)
    A = jz_vm_int((int32_t)jz_value_array(B)->count);
    NEXT;
  OP(STRING_LENGTH) {
    size_t length = jz_string_count(B);
    if (length > INT32_MAX) {
      FAIL("The string is too long to count its characters");
    }
    A = jz_vm_int((int32_t)length);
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
    if (!jz_struct_new(vm->script->program.structs[jz_decode_bx(code)], &A)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  OP(MAKE_STRUCT) {
    const jz_struct_info* info = vm->script->program.structs[jz_decode_bx(code)];
    jz_value* fields = &A + 1;
    if (!jz_struct_make(info, fields, &A)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  }
  OP(BOX) {
    jz_value* values = &A;
    if (!jz_struct_box(vm->script->program.structs[jz_decode_bx(code)], values,
                       values)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  }
  OP(UNBOX)
    jz_struct_unbox(B, &A);
    NEXT;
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
  OP(RESERVE_ARRAY) {
    int64_t count = (int64_t)B.i32 - C.i32;
    if (!jz_array_new(count > 0 ? (size_t)count : 0, &A)) {
      OUT_OF_MEMORY;
    }
    NEXT;
  }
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
    jz_frame* callee_frame;
    jz_value* base;
    bool boxes_result;
  OP(CALL)
    STEP;
    function = &functions[jz_decode_bx(code)];
    callee_frame = frame + 1;
    base = &A;
    boxes_result = false;
    frame->pc = pc;
    if (!jz_vm_has_room(vm, callee_frame, function, base)
        && !jz_vm_enter_block(vm, &callee_frame, function, &base,
                              function->param_registers, false)) {
      FAIL("Stack overflow");
    }
  enter:
    frame = callee_frame;
    frame->function = function;
    frame->base = base;
    frame->boxes_result = boxes_result;
    pc = function->code;
    regs = base;
    NEXT;
  OP(CALL_VALUE) {
    STEP;
    base = &A;
    bool is_closure = B.tag == JZ_TAG_CLOSURE;
    function = jz_value_function(B);
    if (function->external) {
      frame->pc = pc;
      if (!jz_vm_call_external(vm, frame, function, base)) {
        goto fail;
      }
      NEXT;
    }
    callee_frame = frame + 1;
    boxes_result = true;
    frame->pc = pc;
    if (!jz_vm_has_room(vm, callee_frame, function, base)
        && !jz_vm_enter_block(vm, &callee_frame, function, &base,
                              function->param_count, true)) {
      FAIL("Stack overflow");
    }
    jz_vm_unbox_args(function, base);
    if (is_closure) {
      jz_vm_load_captures(jz_value_closure(B), base);
    }
    goto enter;
  }
  OP(TAIL_CALL)
    STEP;
    function = &functions[jz_decode_bx(code)];
    callee_frame = frame;
    base = &A;
    boxes_result = frame->boxes_result;
    if (!jz_vm_move_tail_args(vm, &callee_frame, function, &base, regs,
                              function->param_registers)) {
      FAIL("Stack overflow");
    }
    goto enter;
  OP(TAIL_CALL_VALUE) {
    STEP;
    base = &A;
    function = jz_value_function(B);
    if (function->external) {
      frame->pc = pc;
      if (!jz_vm_call_external(vm, frame, function, base)) {
        goto fail;
      }
      NEXT;
    }
    /* The arguments can overwrite the register of the closure */
    jz_value* source = &B;
    jz_value callee = jz_value_take(source);
    callee_frame = frame;
    boxes_result = frame->boxes_result;
    if (!jz_vm_move_tail_args(vm, &callee_frame, function, &base, regs,
                              function->param_count)) {
      *source = callee;
      FAIL("Stack overflow");
    }
    jz_vm_unbox_args(function, base);
    if (callee.tag == JZ_TAG_CLOSURE) {
      jz_vm_load_captures(jz_value_closure(callee), base);
    }
    jz_value_clear(&callee);
    goto enter;
  }
  }
  OP(CALL_EXTERNAL)
    frame->pc = pc;
    if (!jz_vm_call_external(vm, frame, &functions[jz_decode_bx(code)], &A)) {
      goto fail;
    }
    NEXT;
  OP(BOX_RESULT)
    frame->boxes_result = true;
    NEXT;
  OP(RETURN)
    regs[0] = jz_value_take(&A);
    goto leave;
  OP(RETURN_STRUCT) {
    const jz_struct_info* info = vm->script->program.structs[jz_decode_bx(code)];
    const jz_value* values = &A;
    if (!frame->boxes_result) {
      for (size_t i = 0; i < info->width; ++i) {
        regs[i] = values[i];
      }
    } else if (!jz_struct_box(info, values, &regs[0])) {
      OUT_OF_MEMORY;
    }
    goto leave;
  }
  OP(LEAVE_BLOCK) {
    const jz_block* block = vm->block;
    for (size_t i = 0; i < block->result_width; ++i) {
      block->result[i] = jz_value_take(&regs[i]);
    }
    vm->block = block->previous;
    goto leave;
  }
  OP(STATEMENT)
    if (!jz_vm_visit(vm, frame, pc)) {
      goto fail;
    }
    NEXT;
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

out_of_range:
  jz_vm_index_error(vm, C.i32, jz_value_array(B)->count);
  goto fail;

out_of_string: {
  size_t count = jz_string_count(B);
  jz_vm_error(vm,
              "The index %d is out of range, the string has %zu character%s",
              C.i32, count, count == 1 ? "" : "s");
}

fail:
  frame->pc = pc;
  jz_vm_fail(vm, frame);
  return false;
/* clang-format on */

#undef OP
#undef NEXT
#undef A
#undef B
#undef C
#undef FAIL
#undef OUT_OF_MEMORY
#undef STEP
#undef JUMP
#undef TEST
}

bool
jz_callback_init(jz_callback* callback, jz_script* script, jz_value callee)
{
  jz_vm* vm = script->vm;
  const jz_function* function = jz_value_function(callee);
  const jz_frame* frame = vm->native.frame + 1;
  jz_block* block = vm->block;
  jz_value* args = vm->native.top;
  bool has_room = vm->nested_count <= JZ_VM_NESTED_MAX
               && frame < vm->frames + JZ_VM_FRAMES_MAX;
  if (has_room && !jz_vm_has_room(vm, frame, function, args)) {
    args = jz_vm_next_block(vm, function, NULL, 0);
    vm->block = block;
    has_room = args != NULL;
  }
  if (!has_room) {
    jz_vm_error(vm, "Stack overflow");
    return false;
  }

  *callback = (jz_callback){vm, callee, function, args};
  return true;
}

bool
jz_callback_call(jz_callback* callback, jz_value* out)
{
  jz_vm* vm = callback->vm;
  const jz_function* function = callback->function;
  jz_value* args = callback->args;
  jz_block* block = vm->block;
  if (args != vm->native.top) {
    vm->block = block->next;
  }

  bool ok = --vm->steps != 0 || jz_vm_ask_guard(vm);
  if (!ok || function->external) {
    ok = ok && jz_vm_call_external(vm, vm->native.frame, function, args);
    for (size_t i = 0; i < function->param_count && !ok; ++i) {
      jz_value_clear(&args[i]);
    }
  } else {
    jz_vm_unbox_args(function, args);
    if (callback->callee.tag == JZ_TAG_CLOSURE) {
      jz_vm_load_captures(jz_value_closure(callback->callee), args);
    }
    jz_frame* frame = vm->native.frame + 1;
    *frame = (jz_frame){function, function->code, args, true};
    ++vm->nested_count;
    ok = jz_vm_loop(vm, frame);
    --vm->nested_count;
  }

  if (ok) {
    *out = jz_value_take(&args[0]);
  }
  vm->block = block;
  return ok;
}

/*
 * After an error, the registers of every frame can still own objects. Clears
 * them from the first register of the call on.
 */
static void
jz_vm_clear_registers(jz_vm* vm, jz_value* base)
{
  const jz_frame* last = &vm->frames[vm->frame_count - 1];
  const jz_value* end = last->base + last->function->register_count;
  for (jz_block* block = vm->block; block; block = block->next) {
    bool is_last = last->base >= block->registers && last->base < block->end;
    for (; base < (is_last ? end : block->end); ++base) {
      jz_value_clear(base);
    }
    if (is_last) {
      break;
    }
    base = block->next ? block->next->registers : NULL;
  }
}

/*
 * Starts after the running `external` function, or from the beginning when
 * there is none. Takes over the arguments, which have to fit.
 */
static bool
jz_vm_call(jz_vm* vm, jz_value callee, jz_value* args, jz_value* out)
{
  const jz_function* function = jz_value_function(callee);
  const jz_native_call outer = vm->native;
  jz_block* outer_block = vm->block;
  jz_script* outer_script = vm->script;
  bool is_nested = outer.function != NULL;

  jz_frame* frame = is_nested ? outer.frame + 1 : vm->frames;
  jz_value* base = is_nested ? outer.top : vm->blocks->registers;
  vm->block = is_nested ? outer_block : vm->blocks;
  vm->was_reported = false;
  if (!is_nested) {
    vm->steps = vm->guard.steps;
  }
  bool has_room = vm->nested_count <= JZ_VM_NESTED_MAX
               && frame < vm->frames + JZ_VM_FRAMES_MAX;
  if (has_room && !jz_vm_has_room(vm, frame, function, base)) {
    base = jz_vm_next_block(vm, function, NULL, 0);
    has_room = base != NULL;
  }
  if (!has_room) {
    for (size_t i = 0; i < function->param_count; ++i) {
      jz_value_clear(&args[i]);
    }
    vm->block = outer_block;
    jz_vm_fail_call(vm, "Stack overflow");
    return false;
  }

  for (size_t i = 0; i < function->param_count; ++i) {
    base[i] = args[i];
  }
  jz_block* block = vm->block;
  vm->script = jz_script_retain(function->script);
  *frame = (jz_frame){function, function->code, base, true};
  bool ok;
  if (function->external) {
    ok = jz_vm_call_external(vm, frame, function, base);
  } else {
    jz_vm_unbox_args(function, base);
    if (callee.tag == JZ_TAG_CLOSURE) {
      jz_vm_load_captures(jz_value_closure(callee), base);
    }
    vm->nested_count += is_nested;
    ok = jz_vm_loop(vm, frame);
    vm->nested_count -= is_nested;
  }

  jz_value result = {.tag = JZ_TAG_NULL};
  if (ok) {
    result = jz_value_take(&base[0]);
  } else {
    if (vm->frame_count == 0) {
      vm->frame_count = (size_t)(frame - vm->frames) + 1;
    }
    if (!vm->was_reported) {
      jz_vm_report(vm, &vm->frames[vm->frame_count - 1]);
    }
    vm->block = block;
    jz_vm_clear_registers(vm, base);
    vm->frame_count = 0;
    vm->error[0] = 0;
  }

  vm->was_reported = !ok && is_nested;
  vm->native = outer;
  vm->block = outer_block;
  vm->script = outer_script;
  if (out && ok) {
    *out = result;
  } else {
    jz_value_clear(&result);
  }
  jz_script_release(function->script);
  return ok;
}

/* Otherwise it reports why no function of the script can be called now */
static bool
jz_script_can_call(jz_script* script)
{
  if (!script->vm) {
    jz_vm_fail_call(NULL, "The machine of the script is gone");
    return false;
  }
  if (script->vm->reporter.is_busy) {
    jz_vm_fail_call(script->vm, "A reporter can't call scripts");
    return false;
  }
  if (script->vm->guard.is_busy) {
    jz_vm_fail_call(script->vm, "A guard can't call scripts");
    return false;
  }
  /* The registers of the running function aren't known then */
  if (jz_structs.releasing > 0) {
    jz_vm_fail_call(script->vm, "A script can't be called to release an object");
    return false;
  }

  return true;
}

bool
jz_script_run(jz_script* script)
{
  if (!script || !jz_script_can_call(script)) {
    return false;
  }

  jz_vm* vm = script->vm;
  const jz_program* program = &script->program;
  jz_value* globals = calloc(program->global_count + 1, sizeof(*globals));
  if (!globals) {
    jz_vm_fail_call(vm, "Out of memory");
    return false;
  }

  jz_script_retain(script);
  jz_value* outer = vm->globals;
  vm->globals = globals;
  const jz_function* main = &program->functions[program->main];
  bool ok =
    jz_vm_call(vm, jz_value_from_pointer(JZ_TAG_FUNCTION, main), NULL, NULL);
  vm->globals = outer;
  for (size_t i = 0; i < program->global_count; ++i) {
    jz_value_clear(&globals[i]);
  }
  free(globals);
  jz_script_release(script);
  return ok;
}

static bool
jz_call_fits(const jz_function* function, const jz_value* args, size_t count)
{
  const jz_type_list params = function->type->function.params;
  if (count != params.count) {
    jz_vm_fail_call(function->script->vm, "`%s` takes %zu argument%s, not %zu",
                    function->name, params.count, params.count == 1 ? "" : "s",
                    count);
    return false;
  }

  for (size_t i = 0; i < count; ++i) {
    if (!jz_value_fits(args[i], params.items[i])) {
      char expected[128];
      jz_type_format(params.items[i], expected, sizeof(expected));
      jz_vm_fail_call(function->script->vm, "Argument %zu of `%s` must be %s",
                      i + 1, function->name, expected);
      return false;
    }
  }

  return true;
}

bool
jz_call(jz_value callee, jz_value* args, size_t arg_count, jz_value* out)
{
  const jz_function* function =
    jz_get_kind(callee) == JZ_KIND_FUNCTION ? jz_value_function(callee) : NULL;
  if (!function || !jz_script_can_call(function->script)
      || !jz_call_fits(function, args, arg_count)) {
    for (size_t i = 0; i < arg_count; ++i) {
      jz_value_clear(&args[i]);
    }
    return false;
  }

  return jz_vm_call(function->script->vm, callee, args, out);
}

jz_script*
jz_script_retain(jz_script* script)
{
  if (script) {
    ++script->count;
  }
  return script;
}

static void
jz_script_unbind(jz_script* script)
{
  jz_vm* vm = script->vm;
  jz_script** link = &vm->scripts;
  while (*link && *link != script) {
    link = &(*link)->next;
  }
  if (!*link) {
    return;
  }

  *link = script->next;
  for (size_t i = 0; i < script->program.function_count; ++i) {
    jz_external* external = script->program.functions[i].host;
    if (external && --external->use_count == 0 && !external->name) {
      jz_external_free(&vm->externals, external);
    }
  }
}

void
jz_script_release(jz_script* script)
{
  if (!script || --script->count > 0) {
    return;
  }

  if (script->vm) {
    jz_script_unbind(script);
    jz_script_free_externals(script);
  }
  jz_program_free(&script->program);
  free(script);
  jz_structs_trim();
}

/* Otherwise it reports that the host has another type for the function */
static bool
jz_script_check_type(const jz_script* script,
                     const jz_function* function,
                     const char* host,
                     const char* origin,
                     bool from_host)
{
  if (!host || jz_type_fits_host(function->type, host, from_host)) {
    return true;
  }

  char declared[256];
  jz_report_mistake(script->vm ? &script->vm->reporter : NULL,
                    function->file,
                    function->line,
                    function->column,
                    "`%s` is %s in the script, but %s in %s",
                    function->name,
                    jz_type_format(function->type, declared, sizeof(declared)),
                    host,
                    origin);
  return false;
}

/* The installed package that a function belongs to, or NULL */
static jz_manifest*
jz_script_package(const jz_script* script, const char* name)
{
  jz_manifest* manifest = script->program.manifests;
  while (manifest && !jz_manifest_owns(manifest, name)) {
    manifest = manifest->next;
  }

  return manifest;
}

/* Lets the library of a package register its functions, after its dependencies */
static bool
jz_script_init_package(jz_script* script, jz_manifest* manifest)
{
  if (manifest->is_started) {
    return true;
  }

  manifest->is_started = true;
  const jz_dependency* dependency = manifest->dependencies;
  for (; dependency; dependency = dependency->next) {
    jz_manifest* other = script->program.manifests;
    while (other && other->name.id != dependency->name.id) {
      other = other->next;
    }
    if (other && !jz_script_init_package(script, other)) {
      return false;
    }
  }

  if (!manifest->is_needed) {
    return true;
  }

  jz_vm* vm = script->vm;
  jz_package_init_fn init;
  if (!jz_native_load(manifest, vm->include, &script->program.arena,
                      &vm->reporter, &init)) {
    return false;
  }
  if (!init) {
    return true;
  }

  jz_package_start start = {.manifest = manifest, .script = script};
  vm->starting = &start;
  bool ok = init(vm);
  vm->starting = NULL;
  if (!ok) {
    jz_report_mistake(&vm->reporter, NULL, 0, 0,
                      "The package `%s` can't start%s%s", manifest->name.text,
                      *start.error ? ": " : "", start.error);
  }
  return ok;
}

/* The functions of the host come first, and maybe no library is needed then */
static bool
jz_script_init_packages(jz_script* script)
{
  const jz_program* program = &script->program;
  for (size_t i = 0; i < program->function_count; ++i) {
    const jz_function* function = &program->functions[i];
    if (function->external
        && !jz_find_external(script->vm->externals, function->host_name)) {
      jz_manifest* manifest = jz_script_package(script, function->host_name);
      if (manifest) {
        manifest->is_needed = true;
      }
    }
  }

  jz_manifest* manifest = program->manifests;
  for (; manifest; manifest = manifest->next) {
    if (!jz_script_init_package(script, manifest)) {
      return false;
    }
  }
  return true;
}

static bool
jz_script_bind_function(jz_script* script, jz_function* function)
{
  const char* name = function->host_name;
  const char* origin = "the host";
  function->host = jz_find_external(script->vm->externals, name);
  if (!function->host) {
    const jz_manifest* manifest = jz_script_package(script, name);
    const char* message = "The host has no function `%s`";
    if (manifest && manifest->file) {
      origin = manifest->file;
      message = "`%s` is missing in %s";
    } else if (manifest) {
      origin = manifest->directory;
      message = "The host has no function `%s`, and %s has no library";
    }

    function->host = jz_find_external(script->externals, name);
    if (!function->host) {
      jz_report_mistake(&script->vm->reporter, function->file, function->line,
                        function->column, message, name, origin);
      return false;
    }
  }

  return jz_script_check_type(script, function, function->host->type, origin,
                              true);
}

bool
jz_script_bind(jz_script* script)
{
  if (!jz_script_init_packages(script)) {
    return false;
  }

  const jz_program* program = &script->program;
  bool ok = true;
  for (size_t i = 0; i < program->function_count; ++i) {
    jz_function* function = &program->functions[i];
    function->script = script;
    if (function->external) {
      ok &= jz_script_bind_function(script, function);
    }
  }
  if (!ok) {
    return false;
  }

  for (size_t i = 0; i < program->function_count; ++i) {
    if (program->functions[i].host) {
      ++program->functions[i].host->use_count;
    }
  }
  script->next = script->vm->scripts;
  script->vm->scripts = script;
  if (script->vm->debugger) {
    jz_debugger_add_script(script->vm->debugger);
  }
  return true;
}

bool
jz_script_find(const jz_script* script,
               const char* name,
               const char* type,
               jz_value* out)
{
  for (size_t i = 0; script && i < script->program.function_count; ++i) {
    const jz_function* function = &script->program.functions[i];
    if (function->can_find && strcmp(function->name, name) == 0) {
      if (!jz_script_check_type(script, function, type, "the host", false)) {
        return false;
      }
      *out = jz_value_from_pointer(JZ_TAG_FUNCTION, function);
      return true;
    }
  }

  return false;
}
