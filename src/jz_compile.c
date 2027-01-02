#include "jz_compile.h"

#include "jz_liveness.h"
#include "jz_memory.h"
#include "jz_value.h"

#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#define JZ_CONSTANT_WINDOW 256

typedef struct jz_loop
{
  size_t breaks;    /* Jumps out of it, see jz_emit_jump_into */
  size_t continues; /* Jumps to where the next round starts */
  int local_count;
  struct jz_loop* parent;
} jz_loop;

/* Code that doesn't always run together with the code around it */
typedef struct jz_region
{
  uint32_t id;
  struct jz_region* parent;
} jz_region;

typedef struct
{
  jz_program* program;
  jz_reporter* reporter;
  bool debugs;
  jmp_buf failure;

  const jz_hir_function* source;
  jz_instruction* code;
  uint32_t* lines;
  uint32_t* scopes; /* Only for a debugger, like `debug_locals` */
  size_t code_count;
  size_t code_capacity;
  jz_debug_local* debug_locals;
  size_t debug_local_count;
  size_t debug_local_capacity;
  const jz_variable* assigned; /* By the statement that is being compiled */
  jz_value* constants;
  size_t constant_count;
  size_t constant_capacity;
  int top;
  int register_count;
  jz_variable** locals;
  size_t local_capacity;
  int local_count;
  jz_loop* loop;
  jz_region region;
  uint32_t region_count;
} jz_compiler;

static _Noreturn void
jz_compile_fail(jz_compiler* compiler, const char* reason)
{
  const jz_hir_function* source = compiler->source;
  jz_report_mistake(compiler->reporter, source->file, source->line,
                    source->column, "Can't compile `%s`: %s", source->name,
                    reason);
  longjmp(compiler->failure, 1);
}

static void*
jz_compile_require(jz_compiler* compiler, void* ptr)
{
  if (!ptr) {
    jz_compile_fail(compiler, "Out of memory");
  }

  return ptr;
}

static void
jz_emit(jz_compiler* compiler, uint32_t line, jz_instruction instruction)
{
  size_t needed = compiler->code_count + 1;
  size_t capacity = compiler->code_capacity; /* The same for all arrays */
  if (compiler->debugs) {
    compiler->scopes = jz_compile_require(
      compiler, jz_grow(compiler->scopes, &capacity, needed, sizeof(uint32_t)));
    capacity = compiler->code_capacity;
    int count = compiler->local_count;
    compiler->scopes[compiler->code_count] =
      count > 0 ? compiler->locals[count - 1]->debug_index : 0;
  }
  compiler->lines = jz_compile_require(
    compiler, jz_grow(compiler->lines, &capacity, needed, sizeof(uint32_t)));
  compiler->code = jz_compile_require(
    compiler, jz_grow(compiler->code, &compiler->code_capacity, needed,
                      sizeof(jz_instruction)));

  compiler->code[compiler->code_count] = instruction;
  compiler->lines[compiler->code_count] = line;
  ++compiler->code_count;
}

static inline void
jz_emit_abc(jz_compiler* compiler,
            uint32_t line,
            jz_opcode op,
            int a,
            int b,
            int c)
{
  jz_emit(compiler, line,
          jz_encode_abc(op, (unsigned)a, (unsigned)b, (unsigned)c));
}

static void
jz_emit_abx(jz_compiler* compiler,
            uint32_t line,
            jz_opcode op,
            int a,
            size_t bx)
{
  if (bx > JZ_MAX_BX) {
    jz_compile_fail(compiler, "The program is too large");
  }

  jz_emit(compiler, line, jz_encode_abx(op, (unsigned)a, (uint32_t)bx));
}

static size_t
jz_emit_jump(jz_compiler* compiler, uint32_t line, jz_opcode op, int a)
{
  jz_emit_abc(compiler, line, op, a, 0, 0);
  return compiler->code_count - 1;
}

static void
jz_patch_jump_to(jz_compiler* compiler, size_t jump, size_t target)
{
  ptrdiff_t offset = (ptrdiff_t)target - (ptrdiff_t)jump - 1;
  if (offset < INT32_MIN || offset > INT32_MAX) {
    jz_compile_fail(compiler, "The function is too large");
  }

  jz_instruction code = compiler->code[jump];
  compiler->code[jump] = jz_encode_abx(jz_decode_op(code), jz_decode_a(code),
                                       (uint32_t)(int32_t)offset);
}

static void
jz_patch_jump(jz_compiler* compiler, size_t jump)
{
  jz_patch_jump_to(compiler, jump, compiler->code_count);
}

/*
 * Jumps to a place that is not known yet. `jumps` is the index after the last
 * jump there, or zero. Each one holds the distance to the one before it.
 */
static void
jz_emit_jump_into(jz_compiler* compiler,
                  uint32_t line,
                  jz_opcode op,
                  int a,
                  size_t* jumps)
{
  size_t distance = *jumps ? compiler->code_count + 1 - *jumps : 0;
  jz_emit_abx(compiler, line, op, a, distance);
  *jumps = compiler->code_count;
}

static void
jz_patch_jumps_to(jz_compiler* compiler, size_t jumps, size_t target)
{
  while (jumps > 0) {
    size_t distance = jz_decode_bx(compiler->code[jumps - 1]);
    jz_patch_jump_to(compiler, jumps - 1, target);
    jumps = distance ? jumps - distance : 0;
  }
}

static void
jz_patch_jumps(jz_compiler* compiler, size_t jumps)
{
  jz_patch_jumps_to(compiler, jumps, compiler->code_count);
}

static jz_region
jz_enter_region(jz_compiler* compiler, jz_region* parent)
{
  *parent = compiler->region;
  return (jz_region){.id = ++compiler->region_count, .parent = parent};
}

static bool
jz_constant_same(jz_value a, jz_value b)
{
  if (a.tag != b.tag) {
    return false;
  }

  switch (a.tag) {
    case JZ_TAG_INT:
      return a.i32 == b.i32;
    case JZ_TAG_FLOAT: /* Tells 0.0 from -0.0 */
      return memcmp(&a.f32, &b.f32, sizeof(a.f32)) == 0;
    case JZ_TAG_FUNCTION:
    case JZ_TAG_ENUM:
      return jz_value_same(a, b);
    case JZ_TAG_STRING: {
      bool equal;
      return jz_value_equal(a, b, &equal) && equal;
    }
    default:
      return false;
  }
}

/* Takes over the value */
static size_t
jz_add_constant(jz_compiler* compiler, jz_value value)
{
  size_t count = compiler->constant_count;
  size_t first = count > JZ_CONSTANT_WINDOW ? count - JZ_CONSTANT_WINDOW : 0;
  for (size_t i = first; i < count; ++i) {
    if (jz_constant_same(compiler->constants[i], value)) {
      jz_value_clear(&value);
      return i;
    }
  }

  jz_value* constants =
    jz_grow(compiler->constants, &compiler->constant_capacity, count + 1,
            sizeof(*constants));
  if (!constants) {
    jz_value_clear(&value);
    jz_compile_fail(compiler, "Out of memory");
  }

  compiler->constants = constants;
  compiler->constants[compiler->constant_count++] = value;
  return count;
}

static void
jz_emit_constant(jz_compiler* compiler,
                 uint32_t line,
                 int dest,
                 jz_value value)
{
  size_t index = jz_add_constant(compiler, value);
  jz_emit_abx(compiler, line, JZ_OP_LOAD_CONST, dest, index);
}

static int
jz_alloc_register(jz_compiler* compiler)
{
  if (compiler->top == (int)JZ_MAX_REGISTERS) {
    jz_compile_fail(compiler, "It needs more than 65536 registers");
  }

  int reg = compiler->top++;
  if (compiler->top > compiler->register_count) {
    compiler->register_count = compiler->top;
  }

  return reg;
}

/* Returns the first of the registers, which follow each other */
static int
jz_alloc_width(jz_compiler* compiler, size_t width)
{
  int first = jz_alloc_register(compiler);
  for (size_t i = 1; i < width; ++i) {
    jz_alloc_register(compiler);
  }

  return first;
}

/* As many as a value of this type takes */
static int
jz_alloc_registers(jz_compiler* compiler, const jz_type* type)
{
  return jz_alloc_width(compiler, jz_type_width(type));
}

static void
jz_emit_clear(jz_compiler* compiler,
              uint32_t line,
              const jz_type* type,
              int reg)
{
  if (jz_type_is_counted(type)) {
    jz_emit_abc(compiler, line, JZ_OP_CLEAR, reg, 0, 0);
  }
}

/* The same for a value that is in a single register, even an inline struct */
static void
jz_emit_clear_boxed(jz_compiler* compiler,
                    uint32_t line,
                    const jz_type* type,
                    int reg)
{
  if (jz_type_is_flat(type) || jz_type_is_counted(type)) {
    jz_emit_abc(compiler, line, JZ_OP_CLEAR, reg, 0, 0);
  }
}

static void
jz_emit_move(jz_compiler* compiler,
             uint32_t line,
             size_t width,
             int dest,
             int source)
{
  jz_emit_abc(compiler, line, width > 1 ? JZ_OP_COPY_VALUES : JZ_OP_MOVE,
              dest, source, width > 1 ? (int)width : 0);
}

static void
jz_emit_copy(jz_compiler* compiler,
             uint32_t line,
             size_t width,
             int dest,
             int source)
{
  jz_emit_abc(compiler, line, width > 1 ? JZ_OP_COPY_VALUES : JZ_OP_COPY,
              dest, source, width > 1 ? (int)width : 0);
}

/* An inline struct has a global for each of its registers */
static void
jz_emit_global(jz_compiler* compiler,
               uint32_t line,
               jz_opcode op,
               const jz_type* type,
               int reg,
               size_t global)
{
  for (size_t i = 0; i < jz_type_width(type); ++i) {
    jz_emit_abx(compiler, line, op, reg + (int)i, global + i);
  }
}

static void
jz_place_local(jz_variable* local, int reg)
{
  local->reg = (uint16_t)reg;
  local->borrow_count = 0;
  local->moved_in = 0;
}

static void
jz_add_debug_local(jz_compiler* compiler, jz_variable* local)
{
  size_t count = compiler->debug_local_count;
  compiler->debug_locals = jz_compile_require(
    compiler, jz_grow(compiler->debug_locals, &compiler->debug_local_capacity,
                      count + 1, sizeof(*compiler->debug_locals)));
  int outer = compiler->local_count;
  compiler->debug_locals[count] = (jz_debug_local){
    .name = local->name.text,
    .type = local->type,
    .outer = outer > 0 ? compiler->locals[outer - 1]->debug_index : 0,
    .reg = local->reg,
    .item_count = local->item_count,
    .is_flat = jz_variable_is_flat(local),
  };
  compiler->debug_local_count = count + 1;
  local->debug_index = (uint32_t)count + 1;
}

static void
jz_add_local(jz_compiler* compiler, jz_variable* local, int reg)
{
  compiler->locals = jz_compile_require(
    compiler, jz_grow(compiler->locals, &compiler->local_capacity,
                      (size_t)compiler->local_count + 1,
                      sizeof(*compiler->locals)));
  jz_place_local(local, reg);
  if (compiler->debugs) {
    jz_add_debug_local(compiler, local);
  }
  compiler->locals[compiler->local_count++] = local;
}

/*
 * Whether an earlier instruction on every way to this place moved it. That is
 * never certain with assignments, a later one can come first in a loop.
 */
static bool
jz_is_moved(const jz_compiler* compiler, const jz_variable* local)
{
  if (local->moved_in == 0 || local->flags & JZ_VARIABLE_ASSIGNED) {
    return false;
  }

  const jz_region* region = &compiler->region;
  for (; region; region = region->parent) {
    if (region->id == local->moved_in) {
      return true;
    }
  }

  return false;
}

/* Whether the register of the variable can own an object */
static bool
jz_variable_is_counted(const jz_variable* variable)
{
  return !jz_variable_is_flat(variable)
      && (jz_type_is_flat(variable->type) || jz_type_is_counted(variable->type));
}

static void
jz_clear_local(jz_compiler* compiler, uint32_t line, const jz_variable* local)
{
  if (jz_variable_is_counted(local) && !jz_is_moved(compiler, local)) {
    jz_emit_abc(compiler, line, JZ_OP_CLEAR, local->reg, 0, 0);
  }
}

static void
jz_clear_locals(jz_compiler* compiler, uint32_t line, int first)
{
  for (int i = compiler->local_count - 1; i >= first; --i) {
    jz_clear_local(compiler, line, compiler->locals[i]);
  }
}

/* The result can be a local, which stays as it is then */
static void
jz_clear_frame(jz_compiler* compiler, uint32_t line, const jz_variable* result)
{
  for (int i = 0; i < compiler->local_count; ++i) {
    if (compiler->locals[i] != result) {
      jz_clear_local(compiler, line, compiler->locals[i]);
    }
  }
}

/*
 * Puts the value into dest, which must be a register that is not in use. An
 * object in dest then belongs to it. An inline struct also takes the registers
 * after dest.
 */
static void
jz_compile_expr(jz_compiler* compiler, const jz_expr* expr, int dest);

/* The same, but an inline struct becomes an object in dest */
static void
jz_compile_boxed(jz_compiler* compiler, const jz_expr* expr, int dest);

/* The same for a struct or an array that can spread over the registers */
static void
jz_compile_flat(jz_compiler* compiler, const jz_expr* expr, int dest);

/* Puts the value where something with the given type is expected */
static void
jz_compile_as(jz_compiler* compiler,
              const jz_expr* expr,
              const jz_type* type,
              int dest)
{
  if (jz_type_is_flat(type)) {
    jz_compile_flat(compiler, expr, dest);
  } else {
    jz_compile_boxed(compiler, expr, dest);
  }
}

/* Puts the value into the registers of a variable, in the form that it has */
static void
jz_compile_variable(jz_compiler* compiler,
                    const jz_expr* expr,
                    const jz_variable* variable,
                    int dest)
{
  if (jz_variable_is_flat(variable)) {
    jz_compile_flat(compiler, expr, dest);
  } else {
    jz_compile_boxed(compiler, expr, dest);
  }
}

/*
 * Finds the struct in registers that a field belongs to, and where the
 * field starts in it. Returns the expression itself if there is none.
 */
static const jz_expr*
jz_flat_root(const jz_expr* expr, int* offset)
{
  *offset = 0;
  while (expr->kind == JZ_EXPR_FIELD && jz_comes_flat(expr->field.object)) {
    const jz_struct_info* info = expr->field.object->type->struct_info;
    *offset += (int)jz_struct_offset(info, expr->field.field);
    expr = expr->field.object;
  }

  return expr;
}

/*
 * A value to read from. Locals are read in place, and everything else goes to
 * temporary registers. The local is the one that keeps the value alive.
 */
typedef struct
{
  int reg;
  bool owned;
  bool boxed; /* Only for inline structs, see jz_comes_boxed */
  jz_variable* local;
  const jz_type* type;
} jz_operand;

static jz_value
jz_new_text(jz_compiler* compiler, const jz_expr* expr)
{
  jz_value value;
  if (!jz_new_string(expr->string, strlen(expr->string), &value)) {
    jz_compile_fail(compiler, "Out of memory");
  }

  return value;
}

static jz_value
jz_enum_constant(const jz_expr* expr)
{
  const jz_type* type = expr->type->kind == JZ_TYPE_OPTIONAL
                        ? expr->type->element
                        : expr->type;
  return jz_value_from_pointer(JZ_TAG_ENUM,
                               &type->enum_info->members[expr->member]);
}

static bool
jz_constant_key(jz_compiler* compiler, const jz_expr* expr, jz_value* out)
{
  switch (expr->kind) {
    case JZ_EXPR_INT:
      *out = jz_int(expr->i32);
      return true;
    case JZ_EXPR_STRING:
      *out = jz_new_text(compiler, expr);
      return true;
    case JZ_EXPR_ENUM:
      *out = jz_enum_constant(expr);
      return true;
    default:
      return false;
  }
}

/* Finds the register of an item if the array is in some and the index known */
static bool
jz_find_item(const jz_expr* expr, int* reg)
{
  const jz_variable* array =
    expr->kind == JZ_EXPR_INDEX ? jz_flat_array(expr->index.object) : NULL;
  if (!array || expr->index.index->kind != JZ_EXPR_INT) {
    return false;
  }

  int32_t index = expr->index.index->i32;
  *reg = array->reg + index;
  return index >= 0 && index < array->item_count;
}

/* An inline struct that comes boxed stays like that */
static jz_operand
jz_compile_operand(jz_compiler* compiler, const jz_expr* expr)
{
  jz_operand operand = {
    .boxed = jz_comes_boxed(expr),
    .type = expr->type,
  };

  /* Arrays in registers never change, so the item needs no borrowing */
  if (jz_find_item(expr, &operand.reg)) {
    return operand;
  }

  int offset;
  const jz_expr* root = jz_flat_root(expr, &offset);
  if (root->kind == JZ_EXPR_LOCAL) {
    operand.local = root->variable;
    operand.reg = operand.local->reg + offset;
    ++operand.local->borrow_count;
    return operand;
  }

  operand.owned = true;
  if (operand.boxed) {
    operand.reg = jz_alloc_register(compiler);
    jz_compile_boxed(compiler, expr, operand.reg);
  } else {
    operand.reg = jz_alloc_registers(compiler, expr->type);
    jz_compile_expr(compiler, expr, operand.reg);
  }
  return operand;
}

static void
jz_finish_operand(jz_compiler* compiler, uint32_t line, jz_operand operand)
{
  if (operand.local) {
    --operand.local->borrow_count;
  }
  if (operand.owned && operand.boxed) {
    jz_emit_clear_boxed(compiler, line, operand.type, operand.reg);
  } else if (operand.owned) {
    jz_emit_clear(compiler, line, operand.type, operand.reg);
  }
}

/*
 * The same for instructions that know the type of the operand. They can read
 * what belongs to a local or a global without counting the reference: a local
 * can't move while something is borrowed from it, and a global never changes
 * while an expression runs, because functions can't assign to it.
 */
static jz_operand
jz_compile_borrowed(jz_compiler* compiler, const jz_expr* expr)
{
  jz_operand operand = {
    .boxed = jz_comes_boxed(expr),
    .type = expr->type,
  };
  bool is_flat = jz_type_is_flat(expr->type) && !operand.boxed;
  bool is_counted = operand.boxed || jz_type_is_counted(expr->type);
  if (is_flat || !is_counted) {
    return jz_compile_operand(compiler, expr);
  }

  if (expr->kind == JZ_EXPR_STRING) {
    operand.reg = jz_alloc_register(compiler);
    size_t constant = jz_add_constant(compiler, jz_new_text(compiler, expr));
    jz_emit_abx(compiler, expr->line, JZ_OP_BORROW_CONST, operand.reg,
                constant);
    return operand;
  }

  if (expr->kind == JZ_EXPR_GLOBAL) {
    operand.reg = jz_alloc_register(compiler);
    jz_emit_abx(compiler, expr->line, JZ_OP_BORROW_GLOBAL, operand.reg,
                expr->variable->index);
    return operand;
  }

  bool is_field = expr->kind == JZ_EXPR_FIELD;
  bool is_item = expr->kind == JZ_EXPR_INDEX
              && expr->index.object->type->kind == JZ_TYPE_ARRAY;
  if (!is_field && !is_item) {
    return jz_compile_operand(compiler, expr);
  }

  operand.reg = jz_alloc_register(compiler);
  int top = compiler->top;
  jz_operand object = jz_compile_borrowed(
    compiler, is_field ? expr->field.object : expr->index.object);
  jz_opcode op;
  int c;
  if (is_field) {
    op = object.owned ? JZ_OP_GET_FIELD : JZ_OP_BORROW_FIELD;
    c = (int)expr->field.field;
  } else {
    jz_operand index = jz_compile_operand(compiler, expr->index.index);
    op = object.owned ? JZ_OP_GET_ITEM : JZ_OP_BORROW_ITEM;
    c = index.reg;
    jz_finish_operand(compiler, expr->line, index);
  }

  jz_emit_abc(compiler, expr->line, op, operand.reg, object.reg, c);
  compiler->top = top;
  operand.owned = object.owned;
  if (object.owned) {
    jz_finish_operand(compiler, expr->line, object);
  } else {
    operand.local = object.local;
  }
  return operand;
}

/* The operand is a struct that is in registers, where it owns nothing */
static jz_operand
jz_compile_flat_operand(jz_compiler* compiler, const jz_expr* expr)
{
  if (jz_comes_flat(expr)) {
    return jz_compile_operand(compiler, expr);
  }

  jz_operand operand = {.type = expr->type};
  operand.reg = jz_alloc_width(compiler, expr->type->struct_info->width);
  jz_compile_flat(compiler, expr, operand.reg);
  return operand;
}

/* The operand is in a single register, so structs are boxed */
static jz_operand
jz_compile_boxed_operand(jz_compiler* compiler, const jz_expr* expr)
{
  if (!jz_comes_flat(expr)) {
    return jz_compile_operand(compiler, expr);
  }

  jz_operand operand = {.owned = true, .boxed = true, .type = expr->type};
  operand.reg = jz_alloc_register(compiler);
  jz_compile_boxed(compiler, expr, operand.reg);
  return operand;
}

/*
 * Whether the last use can take the value out of the variable. A debugger still
 * shows it after that, unless the statement replaces it anyway.
 */
static bool
jz_can_move(const jz_compiler* compiler, const jz_variable* local)
{
  return local->borrow_count == 0
      && (!compiler->debugs || compiler->assigned == local);
}

static void
jz_compile_local(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  jz_variable* local = expr->variable;
  /*
   * Moving on the last use keeps the count at 1, which lets updates change the
   * object in place.
   */
  bool last = expr->is_last_use && jz_can_move(compiler, local);
  if (jz_variable_is_flat(local)) {
    jz_emit_copy(compiler, expr->line, jz_variable_width(local), dest,
                 local->reg);
  } else if (last && jz_variable_is_counted(local)) {
    local->moved_in = compiler->region.id;
    jz_emit_abc(compiler, expr->line, JZ_OP_MOVE, dest, local->reg, 0);
  } else {
    jz_emit_abc(compiler, expr->line, JZ_OP_COPY, dest, local->reg, 0);
  }
}

static void
jz_compile_unary(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  bool is_float = expr->operand->type->kind == JZ_TYPE_FLOAT;
  jz_opcode op = JZ_OP_NOT;
  if (expr->kind == JZ_EXPR_NEGATE) {
    op = is_float ? JZ_OP_NEG_F32 : JZ_OP_NEG_I32;
  } else if (expr->kind == JZ_EXPR_CONVERT) {
    op = is_float ? JZ_OP_F32_TO_I32 : JZ_OP_I32_TO_F32;
  }

  int top = compiler->top;
  jz_operand operand = jz_compile_operand(compiler, expr->operand);
  jz_emit_abc(compiler, expr->line, op, dest, operand.reg, 0);
  jz_finish_operand(compiler, expr->line, operand);
  compiler->top = top;
}

static jz_opcode
jz_arithmetic_opcode(jz_binary_op op, const jz_type* type)
{
  bool is_float = type->kind == JZ_TYPE_FLOAT;
  switch (op) {
    case JZ_BINARY_ADD:
      if (type->kind == JZ_TYPE_STRING) {
        return JZ_OP_ADD_STRING;
      }
      return is_float ? JZ_OP_ADD_F32 : JZ_OP_ADD_I32;
    case JZ_BINARY_SUB:
      return is_float ? JZ_OP_SUB_F32 : JZ_OP_SUB_I32;
    case JZ_BINARY_MUL:
      return is_float ? JZ_OP_MUL_F32 : JZ_OP_MUL_I32;
    case JZ_BINARY_DIV:
      return is_float ? JZ_OP_DIV_F32 : JZ_OP_DIV_I32;
    case JZ_BINARY_MOD:
      return is_float ? JZ_OP_MOD_F32 : JZ_OP_MOD_I32;
    case JZ_BINARY_LT:
    case JZ_BINARY_GT:
      if (type->kind == JZ_TYPE_STRING) {
        return JZ_OP_LT_STRING;
      }
      return is_float ? JZ_OP_LT_F32 : JZ_OP_LT_I32;
    case JZ_BINARY_LE:
    case JZ_BINARY_GE:
      if (type->kind == JZ_TYPE_STRING) {
        return JZ_OP_LE_STRING;
      }
      return is_float ? JZ_OP_LE_F32 : JZ_OP_LE_I32;
    default:
      return is_float ? JZ_OP_EQ_F32 : JZ_OP_EQ_I32;
  }
}

/* Finds integers that fit into C, even when a subtraction negates them */
static bool
jz_small_int(const jz_expr* expr, int* out)
{
  if (expr->kind != JZ_EXPR_INT || expr->i32 < -INT16_MAX
      || expr->i32 > INT16_MAX) {
    return false;
  }

  *out = expr->i32;
  return true;
}

static bool
jz_is_number(const jz_expr* expr)
{
  const jz_type* type = expr->binary.lhs->type;
  return type == expr->binary.rhs->type
      && (type->kind == JZ_TYPE_INT || type->kind == JZ_TYPE_FLOAT);
}

static void
jz_emit_with_operand(jz_compiler* compiler,
                     uint32_t line,
                     jz_opcode op,
                     int a,
                     const jz_expr* expr,
                     int c)
{
  int top = compiler->top;
  jz_operand operand = jz_compile_operand(compiler, expr);
  jz_emit_abc(compiler, line, op, a, operand.reg, c);
  jz_finish_operand(compiler, line, operand);
  compiler->top = top;
}

/* Handles arithmetic with a small integer */
static bool
jz_compile_int_immediate(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  const jz_expr* lhs = expr->binary.lhs;
  int value;
  bool right = jz_small_int(expr->binary.rhs, &value);
  if (!right && !jz_small_int(lhs, &value)) {
    return false;
  }

  jz_opcode op;
  switch (expr->binary.op) {
    case JZ_BINARY_ADD:
      op = JZ_OP_ADD_INT;
      break;
    case JZ_BINARY_SUB:
      op = JZ_OP_ADD_INT;
      value = -value;
      break;
    case JZ_BINARY_MUL:
      op = JZ_OP_MUL_INT;
      break;
    case JZ_BINARY_DIV:
      op = JZ_OP_DIV_INT;
      break;
    case JZ_BINARY_MOD:
      op = JZ_OP_MOD_INT;
      break;
    default:
      return false;
  }

  bool commutes = op == JZ_OP_MUL_INT || expr->binary.op == JZ_BINARY_ADD;
  bool divides = op == JZ_OP_DIV_INT || op == JZ_OP_MOD_INT;
  if ((!right && !commutes) || (divides && value <= 0)) {
    return false;
  }

  jz_emit_with_operand(compiler, expr->line, op, dest,
                       right ? lhs : expr->binary.rhs, value);
  return true;
}

/* Handles adding, subtracting and multiplying by a constant */
static bool
jz_compile_float_constant(jz_compiler* compiler,
                          const jz_expr* expr,
                          int dest)
{
  jz_binary_op kind = expr->binary.op;
  const jz_expr* lhs = expr->binary.lhs;
  const jz_expr* rhs = expr->binary.rhs;
  bool commutes = kind == JZ_BINARY_ADD || kind == JZ_BINARY_MUL;
  bool right = rhs->kind == JZ_EXPR_FLOAT;
  if ((!commutes && kind != JZ_BINARY_SUB)
      || (!right && !(commutes && lhs->kind == JZ_EXPR_FLOAT))) {
    return false;
  }

  float value = right ? rhs->f32 : lhs->f32;
  size_t index = jz_add_constant(
    compiler, jz_float(kind == JZ_BINARY_SUB ? -value : value));
  if (index > UINT16_MAX) {
    return false;
  }

  jz_opcode op = kind == JZ_BINARY_MUL ? JZ_OP_MUL_CONST : JZ_OP_ADD_CONST;
  jz_emit_with_operand(compiler, expr->line, op, dest, right ? lhs : rhs,
                       (int)index);
  return true;
}

/*
 * Appends to the left string when nothing else uses it, which makes building a
 * long string piece by piece fast.
 */
static bool
jz_compile_string_append(jz_compiler* compiler,
                         const jz_expr* expr,
                         int dest)
{
  const jz_expr* lhs = expr->binary.lhs;
  bool is_last = lhs->kind == JZ_EXPR_LOCAL && lhs->is_last_use
              && jz_can_move(compiler, lhs->variable);
  bool is_new = lhs->kind == JZ_EXPR_BINARY || lhs->kind == JZ_EXPR_CALL;
  if (!is_last && !is_new) {
    return false;
  }

  int top = compiler->top;
  jz_compile_expr(compiler, lhs, dest);
  jz_operand rhs = jz_compile_borrowed(compiler, expr->binary.rhs);
  jz_emit_abc(compiler, expr->line, JZ_OP_APPEND_STRING, dest, rhs.reg, 0);
  jz_finish_operand(compiler, expr->line, rhs);
  compiler->top = top;
  return true;
}

/* For two values of the same type */
static jz_opcode
jz_equality_opcode(const jz_type* type)
{
  switch (type->kind) {
    case JZ_TYPE_INT:
      return JZ_OP_EQ_I32;
    case JZ_TYPE_FLOAT:
      return JZ_OP_EQ_F32;
    case JZ_TYPE_STRING:
      return JZ_OP_EQ_STRING;
    case JZ_TYPE_ENUM:
      return type->enum_info->has_values ? JZ_OP_EQ : JZ_OP_EQ_SAME;
    default:
      return JZ_OP_EQ;
  }
}

/* Compares two structs in registers, and jumps when it finds a difference */
static void
jz_compile_fields_equal(jz_compiler* compiler,
                        uint32_t line,
                        const jz_struct_info* info,
                        int dest,
                        int lhs,
                        int rhs,
                        size_t* jumps)
{
  for (size_t i = 0; i < info->fields.count; ++i) {
    const jz_type* type = info->fields.items[i].type;
    int offset = (int)jz_struct_offset(info, i);
    if (jz_type_is_flat(type)) {
      jz_compile_fields_equal(compiler, line, type->struct_info, dest,
                              lhs + offset, rhs + offset, jumps);
    } else {
      jz_emit_abc(compiler, line, jz_equality_opcode(type), dest,
                  lhs + offset, rhs + offset);
      jz_emit_jump_into(compiler, line, JZ_OP_JUMP_FALSE, dest, jumps);
    }
  }
}

static void
jz_compile_struct_equality(jz_compiler* compiler,
                           const jz_expr* expr,
                           int dest)
{
  int top = compiler->top;
  jz_operand lhs = jz_compile_flat_operand(compiler, expr->binary.lhs);
  jz_operand rhs = jz_compile_flat_operand(compiler, expr->binary.rhs);

  size_t different = 0;
  jz_emit_abc(compiler, expr->line, JZ_OP_LOAD_BOOL, dest, 1, 0);
  jz_compile_fields_equal(compiler, expr->line, lhs.type->struct_info, dest,
                          lhs.reg, rhs.reg, &different);
  jz_patch_jumps(compiler, different);
  if (expr->binary.op == JZ_BINARY_NE) {
    jz_emit_abc(compiler, expr->line, JZ_OP_NOT, dest, dest, 0);
  }

  jz_finish_operand(compiler, expr->line, rhs);
  jz_finish_operand(compiler, expr->line, lhs);
  compiler->top = top;
}

static bool
jz_is_equality(const jz_expr* expr)
{
  return expr->kind == JZ_EXPR_BINARY
      && (expr->binary.op == JZ_BINARY_EQ || expr->binary.op == JZ_BINARY_NE);
}

/* What is compared with null, or NULL if nothing is */
static const jz_expr*
jz_null_test(const jz_expr* expr)
{
  if (!jz_is_equality(expr)) {
    return NULL;
  }

  return expr->binary.rhs->kind == JZ_EXPR_NULL ? expr->binary.lhs
       : expr->binary.lhs->kind == JZ_EXPR_NULL ? expr->binary.rhs
                                                : NULL;
}

static void
jz_compile_null_test(jz_compiler* compiler,
                     const jz_expr* expr,
                     const jz_expr* value,
                     int dest)
{
  int top = compiler->top;
  jz_operand operand = jz_compile_boxed_operand(compiler, value);
  jz_emit_abc(compiler, expr->line, JZ_OP_IS_NULL, dest, operand.reg, 0);
  if (expr->binary.op == JZ_BINARY_NE) {
    jz_emit_abc(compiler, expr->line, JZ_OP_NOT, dest, dest, 0);
  }
  jz_finish_operand(compiler, expr->line, operand);
  compiler->top = top;
}

static void
jz_compile_binary(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  const jz_expr* tested = jz_null_test(expr);
  if (tested) {
    jz_compile_null_test(compiler, expr, tested, dest);
    return;
  }

  jz_binary_op kind = expr->binary.op;
  const jz_type* type = expr->binary.lhs->type;
  bool is_equality = jz_is_equality(expr);
  bool is_same_type = type == expr->binary.rhs->type;
  bool is_flat = jz_comes_flat(expr->binary.lhs)
              || jz_comes_flat(expr->binary.rhs) || jz_type_is_flat(type);
  if (is_equality && is_same_type && is_flat) {
    jz_compile_struct_equality(compiler, expr, dest);
    return;
  }

  jz_opcode op = !is_equality ? jz_arithmetic_opcode(kind, type)
               : is_same_type ? jz_equality_opcode(type)
                              : JZ_OP_EQ;

  bool done = false;
  if (op == JZ_OP_ADD_STRING) {
    done = jz_compile_string_append(compiler, expr, dest);
  } else if (type->kind == JZ_TYPE_INT && !is_equality) {
    done = jz_compile_int_immediate(compiler, expr, dest);
  } else if (type->kind == JZ_TYPE_FLOAT && !is_equality) {
    done = jz_compile_float_constant(compiler, expr, dest);
  }
  if (done) {
    return;
  }

  /* Comparing any two values needs their tags */
  bool typed = op == JZ_OP_ADD_STRING || op == JZ_OP_EQ_STRING
            || op == JZ_OP_LT_STRING || op == JZ_OP_LE_STRING;
  int top = compiler->top;
  jz_operand lhs = typed ? jz_compile_borrowed(compiler, expr->binary.lhs)
                         : jz_compile_boxed_operand(compiler, expr->binary.lhs);
  jz_operand rhs = typed ? jz_compile_borrowed(compiler, expr->binary.rhs)
                         : jz_compile_boxed_operand(compiler, expr->binary.rhs);

  /* a > b is b < a, the operands are still evaluated from left to right */
  bool swap = kind == JZ_BINARY_GT || kind == JZ_BINARY_GE;
  jz_emit_abc(compiler, expr->line, op, dest,
              swap ? rhs.reg : lhs.reg, swap ? lhs.reg : rhs.reg);
  if (kind == JZ_BINARY_NE) {
    jz_emit_abc(compiler, expr->line, JZ_OP_NOT, dest, dest, 0);
  }

  jz_finish_operand(compiler, expr->line, rhs);
  jz_finish_operand(compiler, expr->line, lhs);
  compiler->top = top;
}

/* `a ?? b` for an inline struct in registers, where `a` is always boxed */
static void
jz_compile_flat_coalesce(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  int top = compiler->top;
  jz_operand lhs = jz_compile_operand(compiler, expr->binary.lhs);
  size_t has_value =
    jz_emit_jump(compiler, expr->line, JZ_OP_JUMP_VALUE, lhs.reg);
  jz_region parent;
  compiler->region = jz_enter_region(compiler, &parent);
  jz_compile_expr(compiler, expr->binary.rhs, dest);
  compiler->region = parent;
  size_t end = jz_emit_jump(compiler, expr->line, JZ_OP_JUMP, 0);
  jz_patch_jump(compiler, has_value);
  jz_emit_abc(compiler, expr->line, JZ_OP_UNBOX, dest, lhs.reg, 0);
  jz_finish_operand(compiler, expr->line, lhs);
  jz_patch_jump(compiler, end);
  compiler->top = top;
}

static void
jz_compile_short_circuit(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  jz_opcode op = expr->kind == JZ_EXPR_AND ? JZ_OP_JUMP_FALSE
               : expr->kind == JZ_EXPR_OR  ? JZ_OP_JUMP_TRUE
                                           : JZ_OP_JUMP_VALUE;
  jz_compile_expr(compiler, expr->binary.lhs, dest);
  size_t end = jz_emit_jump(compiler, expr->line, op, dest);
  jz_region parent;
  compiler->region = jz_enter_region(compiler, &parent);
  jz_compile_boxed(compiler, expr->binary.rhs, dest);
  compiler->region = parent;
  jz_patch_jump(compiler, end);
}

/* Reads a part of a struct that is in registers or globals */
static void
jz_compile_flat_field(jz_compiler* compiler,
                      const jz_expr* expr,
                      const jz_expr* root,
                      int offset,
                      int dest)
{
  const jz_type* type = jz_declared_type(expr);
  if (root->kind == JZ_EXPR_GLOBAL) {
    jz_emit_global(compiler, expr->line, JZ_OP_GET_GLOBAL, type, dest,
                   root->variable->index + (size_t)offset);
    return;
  }

  if (root->kind == JZ_EXPR_LOCAL) {
    jz_emit_copy(compiler, expr->line, jz_type_width(type), dest,
                 root->variable->reg + offset);
    return;
  }

  int top = compiler->top;
  int object = jz_alloc_registers(compiler, root->type);
  jz_compile_expr(compiler, root, object);
  jz_emit_copy(compiler, expr->line, jz_type_width(type), dest,
               object + offset);
  compiler->top = top;
}

/* Reads an item of an array that is in registers */
static void
jz_compile_flat_item(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  int reg;
  if (jz_find_item(expr, &reg)) {
    jz_emit_abc(compiler, expr->line, JZ_OP_COPY, dest, reg, 0);
    return;
  }

  int top = compiler->top;
  const jz_variable* array = expr->index.object->variable;
  jz_operand index = jz_compile_operand(compiler, expr->index.index);
  jz_emit_abx(compiler, expr->line, JZ_OP_CHECK_INDEX, index.reg,
              array->item_count);
  jz_emit_abc(compiler, expr->line, JZ_OP_GET_VALUE, dest, array->reg,
              index.reg);
  jz_finish_operand(compiler, expr->line, index);
  compiler->top = top;
}

static void
jz_compile_access(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  int offset;
  const jz_expr* root = jz_flat_root(expr, &offset);
  if (root != expr) {
    jz_compile_flat_field(compiler, expr, root, offset, dest);
    return;
  }

  if (expr->kind == JZ_EXPR_INDEX && jz_flat_array(expr->index.object)) {
    jz_compile_flat_item(compiler, expr, dest);
    return;
  }

  int top = compiler->top;
  if (expr->kind == JZ_EXPR_FIELD) {
    bool can_take = expr->field.can_take
                 && (jz_comes_boxed(expr) || jz_type_is_counted(expr->type));
    if (can_take && jz_can_move(compiler, expr->field.object->variable)) {
      jz_emit_abc(compiler, expr->line, JZ_OP_TAKE_FIELD, dest,
                  expr->field.object->variable->reg, (int)expr->field.field);
      return;
    }
    jz_operand object = jz_compile_borrowed(compiler, expr->field.object);
    jz_emit_abc(compiler, expr->line, JZ_OP_GET_FIELD, dest, object.reg,
                (int)expr->field.field);
    jz_finish_operand(compiler, expr->line, object);
  } else {
    bool is_dict = expr->index.object->type->kind == JZ_TYPE_DICT;
    jz_operand object = jz_compile_borrowed(compiler, expr->index.object);
    jz_value key;
    if (is_dict && jz_constant_key(compiler, expr->index.index, &key)) {
      size_t constant = jz_add_constant(compiler, key);
      if (constant <= UINT16_MAX) {
        jz_emit_abc(compiler, expr->line, JZ_OP_GET_CONST_KEY, dest,
                    object.reg, (int)constant);
        jz_finish_operand(compiler, expr->line, object);
        compiler->top = top;
        return;
      }
    }
    jz_opcode op = is_dict                             ? JZ_OP_GET_KEY
                 : object.type->kind == JZ_TYPE_STRING ? JZ_OP_GET_CHAR
                                                       : JZ_OP_GET_ITEM;
    jz_operand index = jz_compile_operand(compiler, expr->index.index);
    jz_emit_abc(compiler, expr->line, op, dest, object.reg, index.reg);
    jz_finish_operand(compiler, expr->line, index);
    jz_finish_operand(compiler, expr->line, object);
  }
  compiler->top = top;
}

/* Makes all registers before the given one belong to something */
static void
jz_alloc_until(jz_compiler* compiler, int end)
{
  while (compiler->top < end) {
    jz_alloc_register(compiler);
  }
}

/* Where the arguments for the first parameters end, counted in registers */
static int
jz_args_width(const jz_expr* expr, size_t count)
{
  if (!jz_is_direct_call(expr)) {
    return (int)count;
  }

  const jz_type_list params = expr->call.function->type->function.params;
  size_t width = 0;
  for (size_t i = 0; i < count; ++i) {
    width += jz_type_width(params.items[i]);
  }

  return (int)width;
}

static void
jz_compile_some_args(jz_compiler* compiler,
                     const jz_expr* expr,
                     int first,
                     bool late)
{
  size_t count = expr->call.arg_count;
  bool is_direct = jz_is_direct_call(expr);
  bool in_order = true;
  for (size_t i = 0; i < count; ++i) {
    in_order &= expr->call.args[i].slot == i;
  }

  for (size_t i = 0; i < count; ++i) {
    const jz_call_arg* arg = &expr->call.args[i];
    if (jz_is_read_late(arg->value) != late) {
      continue;
    }
    int reg = first + jz_args_width(expr, arg->slot);
    size_t end = in_order ? i + 1 : count;
    jz_alloc_until(compiler, first + jz_args_width(expr, end));
    if (is_direct) {
      const jz_type* function = expr->call.function->type;
      jz_compile_as(compiler, arg->value,
                    function->function.params.items[arg->slot], reg);
    } else {
      jz_compile_boxed(compiler, arg->value, reg);
    }
  }
}

/* The arguments go into consecutive registers, which start at the top */
static void
jz_compile_args_at(jz_compiler* compiler, const jz_expr* expr, int first)
{
  jz_compile_some_args(compiler, expr, first, false);
  jz_compile_some_args(compiler, expr, first, true);
}

/*
 * The arguments become the first registers of the called function. The result,
 * which takes `width` registers, replaces them. Returns the first register.
 */
static int
jz_compile_args(jz_compiler* compiler,
                const jz_expr* expr,
                int dest,
                int width)
{
  int window = dest + width == compiler->top ? dest : compiler->top;
  jz_alloc_until(compiler, window + width);
  jz_compile_args_at(compiler, expr, window);
  return window;
}

static void
jz_compile_variant(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  int top = compiler->top;
  int window = dest == compiler->top - 1 ? dest : jz_alloc_register(compiler);
  jz_compile_args_at(compiler, expr, window + 1);
  size_t member = jz_add_constant(
    compiler, jz_value_from_pointer(JZ_TAG_ENUM, expr->call.member));
  jz_emit_abx(compiler, expr->line, JZ_OP_MAKE_VARIANT, window, member);
  if (window != dest) {
    jz_emit_abc(compiler, expr->line, JZ_OP_MOVE, dest, window, 0);
  }
  compiler->top = top;
}

/* Runs a short callback of a builtin in a loop, or returns false */
static bool
jz_compile_inline_call(jz_compiler* compiler, const jz_expr* expr, int dest);

static void
jz_compile_call(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  if (jz_compile_inline_call(compiler, expr, dest)) {
    return;
  }

  if (jz_is_array_length(expr)) {
    const jz_variable* array = jz_flat_array(expr->call.args[0].value);
    if (array) {
      jz_emit_abx(compiler, expr->line, JZ_OP_LOAD_INT, dest,
                  array->item_count);
      return;
    }
  }

  int top = compiler->top;
  if (jz_is_builtin_call(expr, ".length")
      && expr->call.args[0].value->type->kind != JZ_TYPE_DICT) {
    jz_operand items =
      jz_compile_borrowed(compiler, expr->call.args[0].value);
    jz_emit_abc(compiler, expr->line,
                items.type->kind == JZ_TYPE_STRING ? JZ_OP_STRING_LENGTH
                                                   : JZ_OP_LENGTH,
                dest, items.reg, 0);
    jz_finish_operand(compiler, expr->line, items);
    compiler->top = top;
    return;
  }

  int width = jz_comes_boxed(expr) ? 1 : (int)jz_type_width(expr->type);
  jz_operand callee = {0};
  if (!expr->call.function) {
    callee = jz_compile_operand(compiler, expr->call.callee);
  }
  int window = jz_compile_args(compiler, expr, dest, width);

  if (expr->call.function) {
    jz_emit_abx(compiler, expr->line,
                expr->call.function->external ? JZ_OP_CALL_EXTERNAL
                                              : JZ_OP_CALL,
                window, expr->call.function->index);
  } else {
    jz_emit_abc(compiler, expr->line, JZ_OP_CALL_VALUE, window, callee.reg, 0);
    jz_finish_operand(compiler, expr->line, callee);
  }

  if (window != dest && width > 1) {
    jz_emit_move(compiler, expr->line, (size_t)width, dest, window);
  } else if (window != dest) {
    jz_emit_abc(compiler, expr->line, JZ_OP_MOVE, dest, window, 0);
  }
  compiler->top = top;
}

/* The value is boxed, and so is every struct on the path */
static void
jz_compile_set_field(jz_compiler* compiler,
                     uint32_t line,
                     const jz_field_init* init,
                     int dest,
                     int value)
{
  int top = compiler->top;
  int last = (int)init->path_length - 1;

  /*
   * Takes the nested structs out so that each one can change in place. They
   * end up in the registers from top on.
   */
  for (int i = 0; i < last; ++i) {
    int nested = jz_alloc_register(compiler);
    jz_emit_abc(compiler, line, JZ_OP_TAKE_FIELD, nested,
                i > 0 ? nested - 1 : dest, init->path[i]);
  }

  for (int i = last; i >= 0; --i) {
    int owner = i > 0 ? top + i - 1 : dest;
    jz_emit_abc(compiler, line, JZ_OP_SET_FIELD, owner, init->path[i], value);
    value = owner;
  }

  compiler->top = top;
}

/* Puts the fields next to each other, and makes the struct in one step */
static bool
jz_compile_new_struct(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  const jz_field_init* inits = expr->structure.inits;
  size_t count = expr->structure.init_count;
  if (count == 0 || count > JZ_DEFERRED_FIELDS_MAX
      || count != expr->type->struct_info->fields.count) {
    return false;
  }

  bool in_order = true;
  for (size_t i = 0; i < count; ++i) {
    if (inits[i].path_length != 1) {
      return false;
    }
    in_order &= inits[i].path[0] == i;
  }

  int top = compiler->top;
  int window = dest == compiler->top - 1 ? dest : jz_alloc_register(compiler);
  for (size_t i = 0; i < count && !in_order; ++i) {
    jz_alloc_register(compiler);
  }
  for (size_t i = 0; i < count; ++i) {
    if (in_order) {
      jz_alloc_register(compiler);
    }
    jz_compile_boxed(compiler, inits[i].value, window + 1 + inits[i].path[0]);
  }

  jz_emit_abx(compiler, expr->line, JZ_OP_MAKE_STRUCT, window,
              expr->type->struct_info->index);
  if (window != dest) {
    jz_emit_abc(compiler, expr->line, JZ_OP_MOVE, dest, window, 0);
  }
  compiler->top = top;
  return true;
}

/* Where a field path leads to in a struct that is in registers from `reg` on */
static int
jz_find_target(const jz_type* type,
               const jz_field_init* init,
               int reg,
               const jz_type** field_type)
{
  for (size_t i = 0; i < init->path_length; ++i) {
    const jz_struct_info* info = type->struct_info;
    reg += (int)jz_struct_offset(info, init->path[i]);
    type = info->fields.items[init->path[i]].type;
  }

  *field_type = type;
  return reg;
}

/* The base is in dest already when `in_place` is set */
static void
jz_compile_flat_update(jz_compiler* compiler,
                       const jz_expr* expr,
                       int dest,
                       bool in_place)
{
  const jz_field_init* inits = expr->structure.inits;
  size_t count = expr->structure.init_count;
  int values[JZ_DEFERRED_FIELDS_MAX];
  int top = compiler->top;
  const jz_type* type;

  /* All fields of the base are copied, so the values can't take any of them */
  ++expr->structure.base->variable->borrow_count;
  for (size_t i = 0; i < count; ++i) {
    jz_find_target(expr->type, &inits[i], dest, &type);
    values[i] = jz_alloc_registers(compiler, type);
    jz_compile_as(compiler, inits[i].value, type, values[i]);
  }
  --expr->structure.base->variable->borrow_count;
  if (!in_place) {
    jz_compile_flat(compiler, expr->structure.base, dest);
  }
  for (size_t i = 0; i < count; ++i) {
    int target = jz_find_target(expr->type, &inits[i], dest, &type);
    jz_emit_move(compiler, expr->line, jz_type_width(type), target,
                 values[i]);
  }
  compiler->top = top;
}

/* The fields go straight into their registers */
static void
jz_compile_flat_struct(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  if (jz_is_deferred_update(expr)) {
    jz_compile_flat_update(compiler, expr, dest, false);
    return;
  }

  if (expr->structure.base) {
    jz_compile_flat(compiler, expr->structure.base, dest);
  }
  for (size_t i = 0; i < expr->structure.init_count; ++i) {
    const jz_field_init* init = &expr->structure.inits[i];
    const jz_type* type;
    int target = jz_find_target(expr->type, init, dest, &type);
    jz_compile_as(compiler, init->value, type, target);
  }
}

static void
jz_compile_struct(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  if (jz_type_is_flat(expr->type)) {
    jz_compile_flat_struct(compiler, expr, dest);
    return;
  }

  const jz_expr* base = expr->structure.base;
  const jz_field_init* inits = expr->structure.inits;
  size_t count = expr->structure.init_count;
  int top = compiler->top;

  if (jz_is_deferred_update(expr)) {
    for (size_t i = 0; i < count; ++i) {
      jz_compile_boxed(compiler, inits[i].value, jz_alloc_register(compiler));
    }
    jz_compile_expr(compiler, base, dest);
    for (size_t i = 0; i < count; ++i) {
      jz_compile_set_field(compiler, expr->line, &inits[i], dest,
                           top + (int)i);
    }
    compiler->top = top;
    return;
  }

  if (base) {
    jz_compile_expr(compiler, base, dest);
  } else if (jz_compile_new_struct(compiler, expr, dest)) {
    return;
  } else {
    jz_emit_abx(compiler, expr->line, JZ_OP_NEW_STRUCT, dest,
                expr->type->struct_info->index);
  }

  for (size_t i = 0; i < count; ++i) {
    int value = jz_alloc_register(compiler);
    jz_compile_boxed(compiler, inits[i].value, value);
    jz_compile_set_field(compiler, expr->line, &inits[i], dest, value);
    compiler->top = top;
  }
}

static bool
jz_is_constant(const jz_expr* expr)
{
  switch (expr->kind) {
    case JZ_EXPR_NULL:
    case JZ_EXPR_BOOL:
    case JZ_EXPR_INT:
    case JZ_EXPR_FLOAT:
    case JZ_EXPR_STRING:
    case JZ_EXPR_ENUM:
      return true;
    case JZ_EXPR_ARRAY:
      for (size_t i = 0; i < expr->collection.item_count; ++i) {
        const jz_collection_item* item = &expr->collection.items[i];
        if (item->spread || !jz_is_constant(item->value)) {
          return false;
        }
      }
      return true;
    default:
      return false;
  }
}

/* The constants own `out`, also when this fails halfway */
static void
jz_fill_constant(jz_compiler* compiler, const jz_expr* expr, jz_value* out)
{
  switch (expr->kind) {
    case JZ_EXPR_BOOL:
      *out = jz_bool(expr->boolean);
      break;
    case JZ_EXPR_FLOAT:
      *out = jz_float(expr->f32);
      break;
    case JZ_EXPR_ARRAY: {
      size_t count = expr->collection.item_count;
      if (!jz_array_new(count, out)) {
        jz_compile_fail(compiler, "Out of memory");
      }
      jz_array_object* array = jz_value_array(*out);
      for (size_t i = 0; i < count; ++i) {
        array->items[i] = jz_null();
        ++array->count;
        jz_fill_constant(compiler, expr->collection.items[i].value,
                         &array->items[i]);
      }
      break;
    }
    default: /* Null stays as it is */
      jz_constant_key(compiler, expr, out);
      break;
  }
}

/* An item that is evaluated, but not in the array or dictionary yet */
typedef struct
{
  jz_operand other; /* Only for a spread */
  int key;          /* Only for a dictionary */
  int value;
} jz_ready_item;

static jz_ready_item
jz_compile_item(jz_compiler* compiler, const jz_collection_item* item)
{
  jz_ready_item ready = {0};
  if (item->spread) {
    ready.other = jz_compile_borrowed(compiler, item->value);
    return ready;
  }

  if (item->key) {
    ready.key = jz_alloc_register(compiler);
    jz_compile_expr(compiler, item->key, ready.key);
  }
  ready.value = jz_alloc_register(compiler);
  jz_compile_boxed(compiler, item->value, ready.value);
  return ready;
}

static void
jz_emit_item(jz_compiler* compiler,
             const jz_collection_item* item,
             jz_ready_item ready,
             bool is_dict,
             int dest)
{
  if (item->spread) {
    jz_emit_abc(compiler, item->value->line,
                is_dict ? JZ_OP_EXTEND_DICT : JZ_OP_EXTEND,
                dest, ready.other.reg, 0);
    jz_finish_operand(compiler, item->value->line, ready.other);
  } else if (is_dict) {
    jz_emit_abc(compiler, item->key->line, JZ_OP_SET_KEY,
                dest, ready.key, ready.value);
  } else {
    jz_emit_abc(compiler, item->value->line, JZ_OP_APPEND,
                dest, ready.value, 0);
  }
}

static void
jz_compile_collection(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  bool is_dict = expr->kind == JZ_EXPR_DICT;
  const jz_collection_item* items = expr->collection.items;
  size_t count = expr->collection.item_count;
  size_t i = 0;

  /* An empty array usually grows, so sharing it would only add a copy */
  if (count > 0 && jz_is_constant(expr)) {
    size_t constant = jz_add_constant(compiler, jz_null());
    jz_fill_constant(compiler, expr, &compiler->constants[constant]);
    jz_emit_abx(compiler, expr->line, JZ_OP_LOAD_CONST, dest, constant);
    return;
  }

  int top = compiler->top;
  if (jz_is_deferred_extension(expr)) {
    jz_ready_item ready[JZ_DEFERRED_FIELDS_MAX];
    for (i = 1; i < count; ++i) {
      ready[i] = jz_compile_item(compiler, &items[i]);
    }
    jz_compile_expr(compiler, items[0].value, dest);
    for (i = 1; i < count; ++i) {
      jz_emit_item(compiler, &items[i], ready[i], is_dict, dest);
    }
    compiler->top = top;
    return;
  }

  if (count > 0 && items[0].spread) {
    jz_compile_expr(compiler, items[0].value, dest);
    i = 1;
  } else if (is_dict) {
    jz_emit_abc(compiler, expr->line, JZ_OP_NEW_DICT, dest, 0, 0);
  } else {
    jz_emit_abx(compiler, expr->line, JZ_OP_NEW_ARRAY, dest, count);
  }

  for (; i < count; ++i) {
    jz_ready_item ready = jz_compile_item(compiler, &items[i]);
    jz_emit_item(compiler, &items[i], ready, is_dict, dest);
    compiler->top = top;
  }
}

static void
jz_compile_closure(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  int top = compiler->top;
  int window = dest == compiler->top - 1 ? dest : jz_alloc_register(compiler);
  const jz_hir_function* function = expr->closure.function;
  for (size_t i = 0; i < function->capture_count; ++i) {
    const jz_type* type = function->captures[i]->type;
    jz_compile_as(compiler, expr->closure.captures[i], type,
                  jz_alloc_registers(compiler, type));
  }

  jz_emit_abx(compiler, expr->line, JZ_OP_CLOSURE, window, function->index);
  if (window != dest) {
    jz_emit_abc(compiler, expr->line, JZ_OP_MOVE, dest, window, 0);
  }
  compiler->top = top;
}

/*
 * The arms that are blocks don't need the register. The type is NULL for them,
 * and otherwise it is what the arms are compiled as.
 */
static void
jz_compile_match(jz_compiler* compiler,
                 const jz_match* match,
                 const jz_type* type,
                 int dest);

/* Leaves a struct in the form that it comes in */
static void
jz_compile_raw(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  switch (expr->kind) {
    case JZ_EXPR_ERROR:
    case JZ_EXPR_NULL:
      jz_emit_abc(compiler, expr->line, JZ_OP_LOAD_NULL, dest, 0, 0);
      break;
    case JZ_EXPR_BOOL:
      jz_emit_abc(compiler, expr->line, JZ_OP_LOAD_BOOL, dest,
                  expr->boolean, 0);
      break;
    case JZ_EXPR_INT:
      jz_emit_abx(compiler, expr->line, JZ_OP_LOAD_INT, dest,
                  (uint32_t)expr->i32);
      break;
    case JZ_EXPR_FLOAT:
      jz_emit_constant(compiler, expr->line, dest, jz_float(expr->f32));
      break;
    case JZ_EXPR_STRING:
      jz_emit_constant(compiler, expr->line, dest,
                       jz_new_text(compiler, expr));
      break;
    case JZ_EXPR_ENUM:
      jz_emit_constant(compiler, expr->line, dest, jz_enum_constant(expr));
      break;
    case JZ_EXPR_VARIANT:
      jz_compile_variant(compiler, expr, dest);
      break;
    case JZ_EXPR_FUNCTION: {
      const jz_function* function =
        &compiler->program->functions[expr->function->index];
      jz_emit_constant(compiler, expr->line, dest,
                       jz_value_from_pointer(JZ_TAG_FUNCTION, function));
      break;
    }
    case JZ_EXPR_CLOSURE:
      jz_compile_closure(compiler, expr, dest);
      break;
    case JZ_EXPR_LOCAL:
      jz_compile_local(compiler, expr, dest);
      break;
    case JZ_EXPR_GLOBAL:
      jz_emit_global(compiler, expr->line, JZ_OP_GET_GLOBAL,
                     expr->variable->type, dest, expr->variable->index);
      break;
    case JZ_EXPR_WIDEN:
      jz_compile_boxed(compiler, expr->operand, dest);
      break;
    case JZ_EXPR_NOT:
    case JZ_EXPR_NEGATE:
    case JZ_EXPR_CONVERT:
      jz_compile_unary(compiler, expr, dest);
      break;
    case JZ_EXPR_BINARY:
      jz_compile_binary(compiler, expr, dest);
      break;
    case JZ_EXPR_AND:
    case JZ_EXPR_OR:
    case JZ_EXPR_COALESCE:
      if (jz_type_is_flat(expr->type)) {
        jz_compile_flat_coalesce(compiler, expr, dest);
      } else {
        jz_compile_short_circuit(compiler, expr, dest);
      }
      break;
    case JZ_EXPR_FIELD:
    case JZ_EXPR_INDEX:
      jz_compile_access(compiler, expr, dest);
      break;
    case JZ_EXPR_CALL:
      jz_compile_call(compiler, expr, dest);
      break;
    case JZ_EXPR_MATCH:
      jz_compile_match(compiler, expr->match, expr->type, dest);
      break;
    case JZ_EXPR_STRUCT:
      jz_compile_struct(compiler, expr, dest);
      break;
    case JZ_EXPR_ARRAY:
    case JZ_EXPR_DICT:
      jz_compile_collection(compiler, expr, dest);
      break;
  }
}

static void
jz_compile_expr(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  jz_compile_as(compiler, expr, expr->type, dest);
}

static void
jz_compile_flat(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  if (expr->kind == JZ_EXPR_ARRAY) {
    for (size_t i = 0; i < expr->collection.item_count; ++i) {
      jz_compile_expr(compiler, expr->collection.items[i].value,
                      dest + (int)i);
    }
    return;
  }
  if (expr->kind == JZ_EXPR_STRUCT) {
    jz_compile_flat_struct(compiler, expr, dest);
    return;
  }
  if (jz_comes_flat(expr)) {
    jz_compile_raw(compiler, expr, dest);
    return;
  }

  int top = compiler->top;
  jz_operand object = jz_compile_borrowed(compiler, expr);
  jz_emit_abc(compiler, expr->line, JZ_OP_UNBOX, dest, object.reg, 0);
  jz_finish_operand(compiler, expr->line, object);
  compiler->top = top;
}

static void
jz_compile_boxed(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  if (!jz_comes_flat(expr)) {
    jz_compile_raw(compiler, expr, dest);
    return;
  }

  /* The object replaces the first of the registers */
  int top = compiler->top;
  int window = dest == compiler->top - 1 ? dest : compiler->top;
  jz_alloc_until(compiler, window + (int)expr->type->struct_info->width);
  jz_compile_raw(compiler, expr, window);
  jz_emit_abx(compiler, expr->line, JZ_OP_BOX, window,
              expr->type->struct_info->index);
  if (window != dest) {
    jz_emit_abc(compiler, expr->line, JZ_OP_MOVE, dest, window, 0);
  }
  compiler->top = top;
}

static void
jz_compile_statements(jz_compiler* compiler, const jz_stmt* stmt);

static void
jz_compile_block(jz_compiler* compiler, uint32_t line, const jz_stmt* body)
{
  int top = compiler->top;
  int local_count = compiler->local_count;
  jz_region parent;
  compiler->region = jz_enter_region(compiler, &parent);
  jz_compile_statements(compiler, body);
  jz_clear_locals(compiler, line, local_count);
  compiler->region = parent;
  compiler->local_count = local_count;
  compiler->top = top;
}

/* Moves a struct out of an object */
static void
jz_emit_unbox(jz_compiler* compiler, uint32_t line, int dest, int object)
{
  jz_emit_abc(compiler, line, JZ_OP_UNBOX, dest, object, 0);
  jz_emit_abc(compiler, line, JZ_OP_CLEAR, object, 0, 0);
}

/* Where a debugger can stop */
static void
jz_emit_statement(jz_compiler* compiler, uint32_t line)
{
  if (compiler->debugs && line > 0) {
    jz_emit_abc(compiler, line, JZ_OP_STATEMENT, 0, 0, 0);
  }
}

/* The subject is in the last register, and the arm removes it */
static void
jz_compile_arm(jz_compiler* compiler,
               const jz_match* match,
               const jz_match_arm* arm,
               const jz_type* type,
               int dest)
{
  int top = compiler->top;
  int local_count = compiler->local_count;
  jz_region parent;
  compiler->region = jz_enter_region(compiler, &parent);

  if (arm->kind == JZ_PATTERN_WILDCARD || arm->kind == JZ_PATTERN_VALUE) {
    jz_emit_clear(compiler, arm->line, match->subject->type, top - 1);
  } else if (arm->member && arm->member->values.count > 0) {
    const jz_field_list values = arm->member->values;
    jz_emit_abc(compiler, arm->line, JZ_OP_UNPACK, top - 1, 0, 0);
    jz_alloc_until(compiler, top + (int)values.count);
    for (size_t i = 0; i < values.count; ++i) {
      const jz_type* value_type = values.items[i].type;
      int reg = top + (int)i;
      if (!arm->locals[i]) {
        jz_emit_clear_boxed(compiler, arm->line, value_type, reg);
      } else if (!jz_variable_is_flat(arm->locals[i])) {
        jz_add_local(compiler, arm->locals[i], reg);
      } else {
        int flat =
          jz_alloc_width(compiler, jz_variable_width(arm->locals[i]));
        jz_emit_unbox(compiler, arm->line, flat, reg);
        jz_add_local(compiler, arm->locals[i], flat);
      }
    }
  }

  if (arm->value) {
    jz_emit_statement(compiler, arm->line);
    jz_compile_as(compiler, arm->value, type, dest);
  } else {
    jz_compile_block(compiler, arm->line, arm->body);
  }

  jz_clear_locals(compiler, arm->line, local_count);
  compiler->region = parent;
  compiler->local_count = local_count;
  compiler->top = top;
}

/* The place of a pattern in the jumps, where null comes after all members */
static size_t
jz_pattern_index(const jz_enum_info* info, const jz_match_arm* arm)
{
  return arm->kind == JZ_PATTERN_NULL ? info->member_count
                                      : (size_t)(arm->member - info->members);
}

static bool
jz_needs_wildcard(const jz_match* match, const jz_enum_info* info, size_t index)
{
  for (size_t i = 0; i < match->arm_count; ++i) {
    const jz_match_arm* arm = &match->arms[i];
    if (arm->kind != JZ_PATTERN_WILDCARD
        && jz_pattern_index(info, arm) == index) {
      return false;
    }
  }

  return true;
}

static void
jz_compile_branch(jz_compiler* compiler,
                  const jz_expr* expr,
                  bool when,
                  size_t* jumps);

/* Compares the subject with the pattern of each arm, one after the other */
static void
jz_compile_value_match(jz_compiler* compiler,
                       const jz_match* match,
                       const jz_type* type,
                       int dest)
{
  int top = compiler->top;
  int reg = jz_alloc_register(compiler);
  jz_compile_expr(compiler, match->subject, reg);
  jz_variable hidden = {.type = match->subject->type, .reg = (uint16_t)reg};

  size_t end = 0;
  for (size_t i = 0; i < match->arm_count; ++i) {
    const jz_match_arm* arm = &match->arms[i];
    jz_expr null = {.kind = JZ_EXPR_NULL, .line = arm->line, .type = &jz_type_null};
    jz_expr subject = {.kind = JZ_EXPR_LOCAL, .line = arm->line, .type = hidden.type, .variable = &hidden};
    jz_expr test = {
      .kind = JZ_EXPR_BINARY,
      .line = arm->line,
      .type = &jz_type_bool,
      .binary = {
        .op = JZ_BINARY_EQ,
        .lhs = &subject,
        .rhs = arm->kind == JZ_PATTERN_NULL ? &null : arm->literal,
      },
    };

    size_t next = 0;
    bool is_last = i + 1 == match->arm_count;
    if (!is_last) {
      jz_compile_branch(compiler, &test, false, &next);
    }
    jz_compile_arm(compiler, match, arm, type, dest);
    if (!is_last) {
      jz_emit_jump_into(compiler, arm->line, JZ_OP_JUMP, 0, &end);
      jz_patch_jumps(compiler, next);
    }
  }

  jz_patch_jumps(compiler, end);
  compiler->top = top;
}

static void
jz_compile_match(jz_compiler* compiler,
                 const jz_match* match,
                 const jz_type* type,
                 int dest)
{
  const jz_type* inner = match->subject->type;
  inner = inner->kind == JZ_TYPE_OPTIONAL ? inner->element : inner;
  if (inner->kind != JZ_TYPE_ENUM) {
    jz_compile_value_match(compiler, match, type, dest);
    return;
  }

  uint32_t line = match->subject->line;
  const jz_type* subject_type = match->subject->type;
  bool is_optional = subject_type->kind == JZ_TYPE_OPTIONAL;
  const jz_enum_info* info =
    is_optional ? subject_type->element->enum_info : subject_type->enum_info;

  int top = compiler->top;
  int subject = jz_alloc_register(compiler);
  jz_compile_expr(compiler, match->subject, subject);
  jz_emit_abx(compiler, line, JZ_OP_SWITCH, subject, info->member_count);

  size_t table = compiler->code_count;
  size_t count = info->member_count + (is_optional ? 1 : 0);
  for (size_t i = 0; i < count; ++i) {
    jz_emit_jump(compiler, line, JZ_OP_JUMP, 0);
  }

  size_t end = 0;
  for (size_t i = 0; i < match->arm_count; ++i) {
    const jz_match_arm* arm = &match->arms[i];
    if (arm->kind != JZ_PATTERN_WILDCARD) {
      jz_patch_jump(compiler, table + jz_pattern_index(info, arm));
    } else {
      for (size_t j = 0; j < count; ++j) {
        if (jz_needs_wildcard(match, info, j)) {
          jz_patch_jump(compiler, table + j);
        }
      }
    }
    jz_compile_arm(compiler, match, arm, type, dest);
    if (i + 1 < match->arm_count) {
      jz_emit_jump_into(compiler, arm->line, JZ_OP_JUMP, 0, &end);
    }
  }

  jz_patch_jumps(compiler, end);
  compiler->top = top;
}

/* Compares numbers without storing the result. Handles nothing else */
static bool
jz_compile_test(jz_compiler* compiler,
                const jz_expr* expr,
                bool when,
                size_t* jumps)
{
  if (expr->kind != JZ_EXPR_BINARY || !jz_is_number(expr)) {
    return false;
  }

  /* The only tests are a == b, a < b and a <= b */
  jz_binary_op kind = expr->binary.op;
  const jz_expr* lhs = expr->binary.lhs;
  const jz_expr* rhs = expr->binary.rhs;
  bool is_float = lhs->type->kind == JZ_TYPE_FLOAT;
  bool swap = kind == JZ_BINARY_GT || kind == JZ_BINARY_GE;
  bool is_equality = jz_is_equality(expr);
  bool is_less = kind == JZ_BINARY_LT || kind == JZ_BINARY_GT;
  bool is_less_equal = kind == JZ_BINARY_LE || kind == JZ_BINARY_GE;
  if (!is_equality && !is_less && !is_less_equal) {
    return false;
  }
  if (kind == JZ_BINARY_NE) {
    when = !when;
  }

  int value;
  bool right = !is_float && jz_small_int(rhs, &value);
  if (right || (!is_float && jz_small_int(lhs, &value))) {
    /* a > 1 is !(a <= 1), and so is 1 < a */
    if (!is_equality && swap == right) {
      is_less = !is_less;
      when = !when;
    }
    jz_opcode op = is_equality ? JZ_OP_TEST_EQ_INT
                 : is_less     ? JZ_OP_TEST_LT_INT
                               : JZ_OP_TEST_LE_INT;
    jz_emit_with_operand(compiler, expr->line, op, when, right ? lhs : rhs,
                         value);
  } else {
    jz_opcode op = is_equality ? JZ_OP_TEST_EQ_I32
                 : is_less     ? JZ_OP_TEST_LT_I32
                               : JZ_OP_TEST_LE_I32;
    if (is_float) {
      op = is_equality ? JZ_OP_TEST_EQ_F32
         : is_less     ? JZ_OP_TEST_LT_F32
                       : JZ_OP_TEST_LE_F32;
    }
    int top = compiler->top;
    jz_operand a = jz_compile_operand(compiler, lhs);
    jz_operand b = jz_compile_operand(compiler, rhs);
    jz_emit_abc(compiler, expr->line, op, when, swap ? b.reg : a.reg,
                swap ? a.reg : b.reg);
    jz_finish_operand(compiler, expr->line, b);
    jz_finish_operand(compiler, expr->line, a);
    compiler->top = top;
  }

  jz_emit_jump_into(compiler, expr->line, JZ_OP_JUMP, 0, jumps);
  return true;
}

/*
 * The same for strings and enums. The operands can't own objects, because there
 * is no place to release them between the test and the jump.
 */
static bool
jz_compile_same_test(jz_compiler* compiler,
                     const jz_expr* expr,
                     bool when,
                     size_t* jumps)
{
  if (!jz_is_equality(expr) || expr->binary.lhs->type != expr->binary.rhs->type) {
    return false;
  }

  const jz_expr* sides[] = {expr->binary.lhs, expr->binary.rhs};
  jz_opcode op = jz_equality_opcode(sides[0]->type);
  if (op != JZ_OP_EQ_SAME && op != JZ_OP_EQ_STRING) {
    return false;
  }
  for (int i = 0; i < 2 && op == JZ_OP_EQ_STRING; ++i) {
    if (sides[i]->kind != JZ_EXPR_LOCAL && sides[i]->kind != JZ_EXPR_STRING) {
      return false;
    }
  }

  int top = compiler->top;
  jz_operand lhs = jz_compile_borrowed(compiler, sides[0]);
  jz_operand rhs = jz_compile_borrowed(compiler, sides[1]);
  jz_emit_abc(compiler, expr->line,
              op == JZ_OP_EQ_SAME ? JZ_OP_TEST_SAME : JZ_OP_TEST_EQ_STRING,
              when == (expr->binary.op == JZ_BINARY_EQ), lhs.reg, rhs.reg);
  jz_finish_operand(compiler, expr->line, rhs);
  jz_finish_operand(compiler, expr->line, lhs);
  compiler->top = top;
  jz_emit_jump_into(compiler, expr->line, JZ_OP_JUMP, 0, jumps);
  return true;
}

/* The same for a comparison of a variable with null */
static bool
jz_compile_null_branch(jz_compiler* compiler,
                       const jz_expr* expr,
                       bool when,
                       size_t* jumps)
{
  const jz_expr* value = jz_null_test(expr);
  if (!value || value->kind != JZ_EXPR_LOCAL || jz_comes_flat(value)) {
    return false;
  }

  bool when_null = when == (expr->binary.op == JZ_BINARY_EQ);
  jz_emit_jump_into(compiler, expr->line,
                    when_null ? JZ_OP_JUMP_NULL : JZ_OP_JUMP_VALUE,
                    value->variable->reg, jumps);
  return true;
}

/* Jumps when the condition is `when`, and continues otherwise */
static void
jz_compile_branch(jz_compiler* compiler,
                  const jz_expr* expr,
                  bool when,
                  size_t* jumps)
{
  if (expr->kind == JZ_EXPR_NOT) {
    jz_compile_branch(compiler, expr->operand, !when, jumps);
    return;
  }

  if (expr->kind == JZ_EXPR_AND || expr->kind == JZ_EXPR_OR) {
    /* The value of the left side that makes the right side irrelevant */
    bool decisive = expr->kind == JZ_EXPR_OR;
    size_t skips = 0;
    jz_compile_branch(compiler, expr->binary.lhs, decisive,
                      decisive == when ? jumps : &skips);
    jz_region parent;
    compiler->region = jz_enter_region(compiler, &parent);
    jz_compile_branch(compiler, expr->binary.rhs, when, jumps);
    compiler->region = parent;
    jz_patch_jumps(compiler, skips);
    return;
  }

  if (jz_compile_test(compiler, expr, when, jumps)
      || jz_compile_same_test(compiler, expr, when, jumps)
      || jz_compile_null_branch(compiler, expr, when, jumps)) {
    return;
  }

  int top = compiler->top;
  jz_operand condition = jz_compile_operand(compiler, expr);
  jz_emit_jump_into(compiler, expr->line,
                    when ? JZ_OP_JUMP_TRUE : JZ_OP_JUMP_FALSE, condition.reg,
                    jumps);
  jz_finish_operand(compiler, expr->line, condition);
  compiler->top = top;
}

static void
jz_compile_if(jz_compiler* compiler, const jz_stmt* stmt)
{
  size_t skip = 0;
  jz_compile_branch(compiler, stmt->value, false, &skip);
  jz_compile_block(compiler, stmt->line, stmt->body);
  if (!stmt->otherwise) {
    jz_patch_jumps(compiler, skip);
    return;
  }

  size_t end = jz_emit_jump(compiler, stmt->line, JZ_OP_JUMP, 0);
  jz_patch_jumps(compiler, skip);
  jz_compile_block(compiler, stmt->line, stmt->otherwise);
  jz_patch_jump(compiler, end);
}

static void
jz_begin_loop(jz_compiler* compiler, jz_loop* loop)
{
  *loop = (jz_loop){
    .local_count = compiler->local_count,
    .parent = compiler->loop,
  };
  compiler->loop = loop;
}

static void
jz_end_loop(jz_compiler* compiler)
{
  jz_patch_jumps(compiler, compiler->loop->breaks);
  compiler->loop = compiler->loop->parent;
}

static void
jz_compile_while(jz_compiler* compiler, const jz_stmt* stmt)
{
  jz_loop loop;
  jz_begin_loop(compiler, &loop);

  bool forever = stmt->value->kind == JZ_EXPR_BOOL && stmt->value->boolean;
  /* The condition comes after the body, which saves a jump in every round */
  if (!forever) {
    jz_emit_jump_into(compiler, stmt->line, JZ_OP_JUMP, 0, &loop.continues);
  }
  size_t start = compiler->code_count;
  jz_compile_block(compiler, stmt->line, stmt->body);
  jz_patch_jumps(compiler, loop.continues);
  jz_emit_statement(compiler, stmt->line);
  size_t repeat = 0;
  if (forever) {
    jz_emit_jump_into(compiler, stmt->line, JZ_OP_JUMP, 0, &repeat);
  } else {
    jz_compile_branch(compiler, stmt->value, true, &repeat);
  }
  jz_patch_jumps_to(compiler, repeat, start);
  jz_end_loop(compiler);
}

/* The index starts at -1, and every round begins with the next one */
static void
jz_compile_for_body(jz_compiler* compiler, const jz_stmt* stmt, int counter)
{
  jz_variable* index = stmt->index;
  if (index) {
    jz_emit_abc(compiler, stmt->line, JZ_OP_ADD_INT, counter, counter, 1);
    int reg = counter;
    if (index->flags & JZ_VARIABLE_ASSIGNED) {
      reg = jz_alloc_register(compiler);
      jz_emit_abc(compiler, stmt->line, JZ_OP_COPY, reg, counter, 0);
    }
    jz_add_local(compiler, index, reg);
  }

  jz_compile_block(compiler, stmt->line, stmt->body);
}

/* Loops over an array that is in registers */
static void
jz_compile_flat_for(jz_compiler* compiler, const jz_stmt* stmt, int counter)
{
  int top = compiler->top;
  int local_count = compiler->local_count;
  const jz_variable* local = jz_flat_array(stmt->value);
  size_t count =
    local ? local->item_count : stmt->value->collection.item_count;
  int array = local ? local->reg : jz_alloc_width(compiler, count);
  if (!local) {
    jz_compile_flat(compiler, stmt->value, array);
  }
  int index = jz_alloc_register(compiler);
  int item = jz_alloc_register(compiler);
  jz_emit_abx(compiler, stmt->line, JZ_OP_LOAD_INT, index, 0);

  jz_loop loop;
  jz_begin_loop(compiler, &loop);
  jz_emit_abc(compiler, stmt->line, JZ_OP_NEXT_VALUE, index, array,
              (int)count);
  size_t skip = jz_emit_jump(compiler, stmt->line, JZ_OP_JUMP, 0);
  size_t start = compiler->code_count;
  jz_add_local(compiler, stmt->local, item);
  jz_compile_for_body(compiler, stmt, counter);
  jz_patch_jumps(compiler, loop.continues);
  jz_emit_abc(compiler, stmt->line, JZ_OP_LOOP_VALUE, index, array,
              (int)count);
  size_t repeat = jz_emit_jump(compiler, stmt->line, JZ_OP_JUMP, 0);
  jz_patch_jump_to(compiler, repeat, start);
  jz_patch_jump(compiler, skip);
  jz_end_loop(compiler);

  compiler->local_count = local_count;
  compiler->top = top;
}

/* Counts from the first argument to the second one, without an array */
static void
jz_compile_range_for(jz_compiler* compiler, const jz_stmt* stmt, int counter)
{
  int top = compiler->top;
  int local_count = compiler->local_count;
  jz_compile_args_at(compiler, stmt->value, top);
  int item = jz_alloc_register(compiler);

  jz_loop loop;
  jz_begin_loop(compiler, &loop);
  size_t skip = jz_emit_jump(compiler, stmt->line, JZ_OP_NEXT_INT, top);
  size_t start = compiler->code_count;
  jz_add_local(compiler, stmt->local, item);
  jz_compile_for_body(compiler, stmt, counter);
  jz_patch_jumps(compiler, loop.continues);
  size_t repeat = jz_emit_jump(compiler, stmt->line, JZ_OP_LOOP_INT, top);
  jz_patch_jump_to(compiler, repeat, start);
  jz_patch_jump(compiler, skip);
  jz_end_loop(compiler);

  compiler->local_count = local_count;
  compiler->top = top;
}

static void
jz_compile_for(jz_compiler* compiler, const jz_stmt* stmt)
{
  int start_top = compiler->top;
  int counter = 0;
  if (stmt->index) {
    counter = jz_alloc_register(compiler);
    jz_emit_abx(compiler, stmt->line, JZ_OP_LOAD_INT, counter, (uint32_t)-1);
  }

  if (jz_is_builtin_call(stmt->value, ".range")) {
    jz_compile_range_for(compiler, stmt, counter);
    compiler->top = start_top;
    return;
  }
  if (jz_flat_array(stmt->value) || jz_array_can_spread(stmt->value)) {
    jz_compile_flat_for(compiler, stmt, counter);
    compiler->top = start_top;
    return;
  }

  int local_count = compiler->local_count;
  int array = jz_alloc_register(compiler);
  int index = jz_alloc_register(compiler);
  int item = jz_alloc_register(compiler);
  int key = stmt->key ? jz_alloc_register(compiler) : 0;
  jz_compile_expr(compiler, stmt->value, array);
  jz_emit_abx(compiler, stmt->line, JZ_OP_LOAD_INT, index, 0);

  /* A `return` inside the loop has to release the array */
  jz_variable hidden = {.type = stmt->value->type};
  jz_add_local(compiler, &hidden, array);

  jz_loop loop;
  jz_begin_loop(compiler, &loop);
  size_t skip = jz_emit_jump(
    compiler, stmt->line, key ? JZ_OP_NEXT_ENTRY : JZ_OP_NEXT, array);
  size_t start = compiler->code_count;
  jz_region parent;
  compiler->region = jz_enter_region(compiler, &parent);
  if (jz_variable_is_flat(stmt->local)) {
    int flat = jz_alloc_width(compiler, jz_variable_width(stmt->local));
    jz_emit_unbox(compiler, stmt->line, flat, item);
    item = flat;
  }
  if (key) {
    jz_add_local(compiler, stmt->key, key);
  }
  jz_add_local(compiler, stmt->local, item);
  jz_compile_for_body(compiler, stmt, counter);
  jz_clear_locals(compiler, stmt->line, loop.local_count);
  compiler->region = parent;
  jz_patch_jumps(compiler, loop.continues);
  size_t repeat = jz_emit_jump(
    compiler, stmt->line, key ? JZ_OP_LOOP_ENTRY : JZ_OP_LOOP, array);
  jz_patch_jump_to(compiler, repeat, start);
  jz_patch_jump(compiler, skip);
  jz_end_loop(compiler);

  compiler->local_count = local_count;
  jz_emit_clear(compiler, stmt->line, stmt->value->type, array);
  compiler->top = start_top;
}

static void
jz_compile_jump_out(jz_compiler* compiler, const jz_stmt* stmt)
{
  jz_loop* loop = compiler->loop;
  jz_clear_locals(compiler, stmt->line, loop->local_count);
  jz_emit_jump_into(compiler, stmt->line, JZ_OP_JUMP, 0,
                    stmt->kind == JZ_STMT_BREAK ? &loop->breaks
                                                : &loop->continues);
}

/*
 * Calls a function whose result is the result of this one. It reuses the
 * frame, so that recursion like this can go on forever. External functions
 * have no frame.
 */
static bool
jz_compile_tail_call(jz_compiler* compiler, const jz_stmt* stmt)
{
  const jz_expr* expr = stmt->value;
  if (expr->kind != JZ_EXPR_CALL
      || (expr->call.function && expr->call.function->external)) {
    return false;
  }

  /* The locals are gone before the call, so it can't use the callee of one */
  int callee = 0;
  if (!expr->call.function) {
    callee = jz_alloc_register(compiler);
    jz_compile_expr(compiler, expr->call.callee, callee);
  }
  int window = jz_compile_args(compiler, expr, jz_alloc_register(compiler), 1);
  jz_clear_frame(compiler, stmt->line, NULL);

  /* The caller expects what this function would have returned */
  const jz_type* result = compiler->source->type->function.result;
  if (jz_type_is_flat(expr->type) && !jz_type_is_flat(result)) {
    jz_emit_abc(compiler, expr->line, JZ_OP_BOX_RESULT, 0, 0, 0);
  }
  if (expr->call.function) {
    jz_emit_abx(compiler, expr->line, JZ_OP_TAIL_CALL, window,
                expr->call.function->index);
  } else {
    jz_emit_abc(compiler, expr->line, JZ_OP_TAIL_CALL_VALUE, window, callee, 0);
    if (jz_type_is_flat(result)) {
      int flat = jz_alloc_registers(compiler, result);
      jz_emit_unbox(compiler, stmt->line, flat, window);
      jz_emit_abx(compiler, stmt->line, JZ_OP_RETURN_STRUCT, flat,
                  result->struct_info->index);
    } else {
      jz_emit_abc(compiler, stmt->line, JZ_OP_RETURN, window, 0, 0);
    }
  }

  return true;
}

static void
jz_compile_return(jz_compiler* compiler, const jz_stmt* stmt)
{
  const jz_expr* value = stmt->value;
  if (!value) {
    jz_clear_frame(compiler, stmt->line, NULL);
    jz_emit_abc(compiler, stmt->line, JZ_OP_RETURN_VOID, 0, 0, 0);
    return;
  }
  if (jz_compile_tail_call(compiler, stmt)) {
    return;
  }

  /* A local stays where it is if it has the right form */
  const jz_type* result = compiler->source->type->function.result;
  bool is_flat = jz_type_is_flat(result);
  const jz_variable* local = NULL;
  int reg;
  if (value->kind == JZ_EXPR_LOCAL
      && jz_variable_is_flat(value->variable) == is_flat) {
    local = value->variable;
    reg = local->reg;
  } else {
    reg = jz_alloc_registers(compiler, result);
    jz_compile_as(compiler, value, result, reg);
  }

  jz_clear_frame(compiler, stmt->line, local);
  if (is_flat) {
    jz_emit_abx(compiler, stmt->line, JZ_OP_RETURN_STRUCT, reg,
                result->struct_info->index);
  } else {
    jz_emit_abc(compiler, stmt->line, JZ_OP_RETURN, reg, 0, 0);
  }
}

static void
jz_compile_assign_local(jz_compiler* compiler, const jz_stmt* stmt)
{
  jz_variable* local = stmt->local;
  const jz_expr* value = stmt->value;

  /* These can write to the register before they are done reading the local */
  bool is_early = value->kind == JZ_EXPR_AND || value->kind == JZ_EXPR_OR
               || value->kind == JZ_EXPR_COALESCE
               || value->kind == JZ_EXPR_CALL || value->kind == JZ_EXPR_MATCH;
  bool is_flat = jz_variable_is_flat(local);
  bool is_counted = jz_variable_is_counted(local);
  if (!is_early && !is_flat && !is_counted) {
    jz_compile_expr(compiler, value, local->reg);
    return;
  }

  /* `a = T { ..a, x: 1 }` only has to change the registers of `x` */
  if (is_flat && value->kind == JZ_EXPR_STRUCT && jz_is_deferred_update(value)
      && value->structure.base->variable == local) {
    jz_compile_flat_update(compiler, value, local->reg, true);
    return;
  }

  int reg = jz_alloc_width(compiler, jz_variable_width(local));
  local->moved_in = 0;
  jz_compile_variable(compiler, value, local, reg);
  if (is_flat) {
    jz_emit_move(compiler, stmt->line, jz_variable_width(local), local->reg,
                 reg);
    return;
  }
  if (is_counted && local->moved_in != compiler->region.id) {
    jz_emit_abc(compiler, stmt->line, JZ_OP_CLEAR, local->reg, 0, 0);
  }
  jz_emit_abc(compiler, stmt->line, JZ_OP_MOVE, local->reg, reg, 0);
}

typedef enum
{
  JZ_INLINE_MAP,
  JZ_INLINE_REDUCE,
  JZ_INLINE_FILTER,
  JZ_INLINE_FIND,
  JZ_INLINE_ANY,
  JZ_INLINE_ALL,
  JZ_INLINE_NONE,
} jz_inline_kind;

static jz_inline_kind
jz_find_inline_kind(const jz_expr* expr)
{
  static const char* const names[] = {
    [JZ_INLINE_MAP] = ".map",
    [JZ_INLINE_REDUCE] = ".reduce",
    [JZ_INLINE_FILTER] = ".filter",
    [JZ_INLINE_FIND] = ".find",
    [JZ_INLINE_ANY] = ".any",
    [JZ_INLINE_ALL] = ".all",
  };

  int kind = 0;
  while (kind < JZ_INLINE_NONE && !jz_is_builtin_call(expr, names[kind])) {
    ++kind;
  }
  return (jz_inline_kind)kind;
}

/* Only for a closure that does nothing but return an expression */
static const jz_hir_function*
jz_inline_callback(const jz_expr* expr, const jz_type* type)
{
  const jz_hir_function* function =
    expr->kind == JZ_EXPR_FUNCTION  ? expr->function
    : expr->kind == JZ_EXPR_CLOSURE ? expr->closure.function
                                    : NULL;
  if (!function || !function->is_closure || function->type != type
      || !function->body || function->body->kind != JZ_STMT_RETURN
      || !function->body->value) {
    return NULL;
  }

  return function;
}

/* Every round reads the captured values, so they can't move */
static void
jz_compile_inline_captures(jz_compiler* compiler, const jz_expr* expr)
{
  if (expr->kind != JZ_EXPR_CLOSURE) {
    return;
  }

  const jz_hir_function* function = expr->closure.function;
  for (size_t i = 0; i < function->capture_count; ++i) {
    jz_variable* capture = function->captures[i];
    int reg = jz_alloc_registers(compiler, capture->type);
    jz_compile_as(compiler, expr->closure.captures[i], capture->type, reg);
    jz_add_local(compiler, capture, reg);
    ++capture->borrow_count;
  }
}

/* One round for an item. The jumps in `found` leave the loop with the item */
static void
jz_compile_inline_round(jz_compiler* compiler,
                        jz_inline_kind kind,
                        const jz_hir_function* function,
                        int item,
                        int dest,
                        size_t* found)
{
  const jz_expr* value = function->body->value;
  uint32_t line = value->line;
  int top = compiler->top;
  int outer_count = compiler->local_count;
  int local_count = outer_count;
  jz_region parent;
  compiler->region = jz_enter_region(compiler, &parent);

  /* A test leaves the item as it is, and nothing has to know if it moved */
  bool is_test = kind != JZ_INLINE_MAP && kind != JZ_INLINE_REDUCE;
  jz_variable* param = &function->params[kind == JZ_INLINE_REDUCE ? 1 : 0];
  int reg = item;
  if (jz_type_is_flat(param->type)) {
    reg = jz_alloc_registers(compiler, param->type);
    jz_emit_abc(compiler, line, JZ_OP_UNBOX, reg, item, 0);
    if (!is_test) {
      jz_emit_abc(compiler, line, JZ_OP_CLEAR, item, 0, 0);
    }
  }

  if (is_test) {
    jz_add_local(compiler, param, reg);
    ++param->borrow_count;
    jz_emit_statement(compiler, function->body->line);
    size_t rejected = 0;
    if (kind == JZ_INLINE_FILTER) {
      jz_compile_branch(compiler, value, false, &rejected);
      jz_emit_abc(compiler, line, JZ_OP_APPEND, dest, item, 0);
    } else {
      jz_compile_branch(compiler, value, kind != JZ_INLINE_ALL, found);
    }
    jz_patch_jumps(compiler, rejected);
    jz_emit_clear_boxed(compiler, line, param->type, item);
  } else {
    jz_variable* total = &function->params[0];
    if (kind == JZ_INLINE_REDUCE) {
      jz_add_local(compiler, total, total->reg);
      ++local_count; /* It stays for the next round */
    }
    jz_add_local(compiler, param, reg);
    jz_emit_statement(compiler, function->body->line);
    if (kind == JZ_INLINE_MAP) {
      int mapped = jz_alloc_register(compiler);
      jz_compile_boxed(compiler, value, mapped);
      jz_emit_abc(compiler, line, JZ_OP_APPEND, dest, mapped, 0);
    } else {
      jz_stmt assign = {
        .line = line,
        .local = total,
        .value = function->body->value,
      };
      const jz_variable* assigned = compiler->assigned;
      compiler->assigned = total;
      jz_compile_assign_local(compiler, &assign);
      compiler->assigned = assigned;
      total->moved_in = 0; /* It has a new value */
    }
    jz_clear_locals(compiler, line, local_count);
  }

  compiler->region = parent;
  compiler->local_count = outer_count;
  compiler->top = top;
}

static bool
jz_compile_inline_call(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  jz_inline_kind kind = jz_find_inline_kind(expr);
  if (kind == JZ_INLINE_NONE) {
    return false;
  }

  const jz_type_list types = expr->call.function->type->function.params;
  const jz_expr* args[3];
  for (size_t i = 0; i < expr->call.arg_count; ++i) {
    args[expr->call.args[i].slot] = expr->call.args[i].value;
  }
  const jz_expr* items = args[0];
  const jz_expr* callback = args[types.count - 1];
  /* A debugger shows a frame for it, but a range can be too large for an array */
  if (compiler->debugs && !jz_is_builtin_call(items, ".range")) {
    return false;
  }
  const jz_hir_function* function =
    jz_inline_callback(callback, types.items[types.count - 1]);
  if (!function) {
    return false;
  }
  if (!jz_analyze_locals(function)) {
    jz_compile_fail(compiler, "Out of memory");
  }

  uint32_t line = expr->line;
  int top = compiler->top;
  int local_count = compiler->local_count;
  bool is_range = jz_is_builtin_call(items, ".range");
  bool is_flat = kind == JZ_INLINE_REDUCE && jz_type_is_flat(expr->type);
  int total = is_flat ? jz_alloc_registers(compiler, expr->type) : dest;
  int loop = jz_alloc_width(compiler, 3); /* See JZ_OP_NEXT */
  size_t arg_count = expr->call.arg_count;
  for (size_t i = 0; i < 2 * arg_count; ++i) {
    const jz_expr* value = expr->call.args[i % arg_count].value;
    if (jz_is_read_late(value) != (i >= arg_count)) {
      continue;
    }
    if (value == callback) {
      jz_compile_inline_captures(compiler, callback);
    } else if (value != items) {
      jz_compile_as(compiler, value, expr->type, total);
    } else if (is_range) {
      jz_compile_args_at(compiler, items, loop);
    } else {
      jz_compile_expr(compiler, items, loop);
    }
  }

  if (!is_range) {
    jz_emit_abx(compiler, line, JZ_OP_LOAD_INT, loop + 1, 0);
  }
  if (kind == JZ_INLINE_MAP && is_range) {
    jz_emit_abc(compiler, line, JZ_OP_RESERVE_ARRAY, dest, loop + 1, loop);
  } else if (kind == JZ_INLINE_MAP) {
    jz_emit_abc(compiler, line, JZ_OP_LENGTH, loop + 2, loop, 0);
    jz_emit_abc(compiler, line, JZ_OP_RESERVE_ARRAY, dest, loop + 2, loop + 1);
  } else if (kind == JZ_INLINE_FILTER) {
    jz_emit_abx(compiler, line, JZ_OP_NEW_ARRAY, dest, 0);
  } else if (kind == JZ_INLINE_REDUCE) {
    jz_place_local(&function->params[0], total);
  }

  size_t found = 0;
  size_t skip = jz_emit_jump(compiler, line,
                             is_range ? JZ_OP_NEXT_INT : JZ_OP_NEXT, loop);
  size_t start = compiler->code_count;
  jz_compile_inline_round(compiler, kind, function, loop + 2, dest, &found);
  size_t repeat = jz_emit_jump(compiler, line,
                               is_range ? JZ_OP_LOOP_INT : JZ_OP_LOOP, loop);
  jz_patch_jump_to(compiler, repeat, start);
  jz_patch_jump(compiler, skip);

  if (kind == JZ_INLINE_FIND) {
    jz_emit_abc(compiler, line, JZ_OP_LOAD_NULL, dest, 0, 0);
  } else if (kind == JZ_INLINE_ANY || kind == JZ_INLINE_ALL) {
    jz_emit_abc(compiler, line, JZ_OP_LOAD_BOOL, dest, kind == JZ_INLINE_ALL,
                0);
  }
  if (found) {
    size_t end = jz_emit_jump(compiler, line, JZ_OP_JUMP, 0);
    jz_patch_jumps(compiler, found);
    if (kind == JZ_INLINE_FIND) {
      jz_emit_abc(compiler, line, JZ_OP_MOVE, dest, loop + 2, 0);
    } else {
      jz_emit_clear_boxed(compiler, line, types.items[0]->element, loop + 2);
      jz_emit_abc(compiler, line, JZ_OP_LOAD_BOOL, dest,
                  kind == JZ_INLINE_ANY, 0);
    }
    jz_patch_jump(compiler, end);
  }

  if (is_flat) {
    jz_emit_abx(compiler, line, JZ_OP_BOX, total,
                expr->type->struct_info->index);
    jz_emit_abc(compiler, line, JZ_OP_MOVE, dest, total, 0);
  }
  jz_clear_locals(compiler, line, local_count);
  if (!is_range) {
    jz_emit_clear(compiler, line, items->type, loop);
  }
  compiler->local_count = local_count;
  compiler->top = top;
  return true;
}

static void
jz_compile_assign_global(jz_compiler* compiler, const jz_stmt* stmt)
{
  int local_count = compiler->local_count;
  if (stmt->local) {
    int old = jz_alloc_registers(compiler, stmt->local->type);
    jz_emit_global(compiler, stmt->line, JZ_OP_TAKE_GLOBAL, stmt->local->type,
                   old, stmt->global->index);
    jz_add_local(compiler, stmt->local, old);
  }

  const jz_type* type = stmt->global->type;
  int value = jz_alloc_registers(compiler, type);
  jz_compile_as(compiler, stmt->value, type, value);
  jz_clear_locals(compiler, stmt->line, local_count);
  jz_emit_global(compiler, stmt->line, JZ_OP_ASSIGN_GLOBAL, type, value,
                 stmt->global->index);
  compiler->local_count = local_count;
}

static void
jz_compile_statement(jz_compiler* compiler, const jz_stmt* stmt)
{
  int top = compiler->top;
  const jz_variable* assigned = compiler->assigned;
  /* A `while` stops at its condition, in every round */
  if (stmt->kind != JZ_STMT_WHILE) {
    jz_emit_statement(compiler, stmt->line);
  }

  switch (stmt->kind) {
    case JZ_STMT_EXPRESSION: {
      jz_operand value = jz_compile_operand(compiler, stmt->value);
      jz_finish_operand(compiler, stmt->line, value);
      break;
    }
    case JZ_STMT_LET_LOCAL: {
      int reg = jz_alloc_width(compiler, jz_variable_width(stmt->local));
      jz_compile_variable(compiler, stmt->value, stmt->local, reg);
      jz_add_local(compiler, stmt->local, reg);
      return;
    }
    case JZ_STMT_LET_GLOBAL: {
      const jz_type* type = stmt->global->type;
      int value = jz_alloc_registers(compiler, type);
      jz_compile_as(compiler, stmt->value, type, value);
      jz_emit_global(compiler, stmt->line, JZ_OP_SET_GLOBAL, type, value,
                     stmt->global->index);
      break;
    }
    case JZ_STMT_ASSIGN_LOCAL:
      compiler->assigned = stmt->local;
      jz_compile_assign_local(compiler, stmt);
      break;
    case JZ_STMT_ASSIGN_GLOBAL:
      compiler->assigned = stmt->local;
      jz_compile_assign_global(compiler, stmt);
      break;
    case JZ_STMT_RETURN:
      jz_compile_return(compiler, stmt);
      break;
    case JZ_STMT_IF:
      jz_compile_if(compiler, stmt);
      break;
    case JZ_STMT_MATCH:
      jz_compile_match(compiler, stmt->match, NULL, top);
      break;
    case JZ_STMT_WHILE:
      jz_compile_while(compiler, stmt);
      break;
    case JZ_STMT_FOR:
      jz_compile_for(compiler, stmt);
      break;
    case JZ_STMT_BREAK:
    case JZ_STMT_CONTINUE:
      jz_compile_jump_out(compiler, stmt);
      break;
  }

  compiler->assigned = assigned;
  compiler->top = top;
}

static void
jz_compile_statements(jz_compiler* compiler, const jz_stmt* stmt)
{
  for (; stmt; stmt = stmt->next) {
    jz_compile_statement(compiler, stmt);
  }
}

static void*
jz_compile_keep(jz_compiler* compiler,
                const void* items,
                size_t count,
                size_t size)
{
  if (count == 0) {
    return NULL;
  }

  void* kept = jz_compile_require(
    compiler, jz_arena_alloc(&compiler->program->arena, count * size));
  memcpy(kept, items, count * size);
  return kept;
}

static void
jz_compile_function(jz_compiler* compiler, const jz_hir_function* source)
{
  jz_function* function = &compiler->program->functions[source->index];
  function->name = source->name;
  function->host_name = source->host_name;
  function->type_args = source->type_args;
  function->type_arg_count = source->type_arg_count;
  function->types = source->types;
  function->file = source->file;
  function->line = source->line;
  function->column = source->column;
  function->can_find = source->can_find;
  function->type = source->type;
  function->external = source->external;
  const jz_type_list params = source->type->function.params;
  function->param_count = params.count;

  compiler->source = source;
  if (function->param_count > JZ_MAX_REGISTERS) {
    jz_compile_fail(compiler, "It has more than 65536 parameters");
  }

  if (source->external) {
    function->register_count =
      function->param_count ? function->param_count : 1;
    return;
  }

  if (!jz_analyze_locals(source)) {
    jz_compile_fail(compiler, "Out of memory");
  }

  compiler->code_count = 0;
  compiler->constant_count = 0;
  compiler->debug_local_count = 0;
  compiler->top = 0;
  compiler->register_count = 1;
  compiler->local_count = 0;
  compiler->region = (jz_region){.id = 1};
  compiler->region_count = 1;

  for (size_t i = 0; i < params.count; ++i) {
    jz_add_local(compiler, &source->params[i],
                 jz_alloc_registers(compiler, params.items[i]));
    function->has_flat_params |= jz_type_is_flat(params.items[i]);
  }
  function->param_registers = (size_t)compiler->top;
  for (size_t i = 0; i < source->capture_count; ++i) {
    jz_variable* capture = source->captures[i];
    jz_add_local(compiler, capture,
                 jz_alloc_registers(compiler, capture->type));
  }
  function->capture_count = (size_t)compiler->top - function->param_registers;

  jz_compile_statements(compiler, source->body);
  jz_clear_frame(compiler, source->line, NULL);
  jz_emit_abc(compiler, source->line, JZ_OP_RETURN_VOID, 0, 0, 0);

  function->register_count = (size_t)compiler->register_count;
  function->code = jz_compile_keep(compiler, compiler->code,
                                   compiler->code_count,
                                   sizeof(*compiler->code));
  function->lines = jz_compile_keep(compiler, compiler->lines,
                                    compiler->code_count,
                                    sizeof(*compiler->lines));
  if (compiler->debugs) {
    compiler->program->debug_functions[source->index] = (jz_debug_function){
      .locals = jz_compile_keep(compiler, compiler->debug_locals,
                                compiler->debug_local_count,
                                sizeof(*compiler->debug_locals)),
      .scopes = jz_compile_keep(compiler, compiler->scopes,
                                compiler->code_count,
                                sizeof(*compiler->scopes)),
    };
  }
  function->code_count = compiler->code_count;
  function->constants = jz_compile_keep(compiler, compiler->constants,
                                        compiler->constant_count,
                                        sizeof(*compiler->constants));
  function->constant_count = compiler->constant_count;

  /* The function owns them now */
  compiler->constant_count = 0;
}

static void
jz_compile_program(jz_compiler* compiler, const jz_hir_program* source)
{
  jz_program* program = compiler->program;
  size_t size = source->function_count * sizeof(jz_function);
  compiler->source = source->main;
  program->functions =
    jz_compile_require(compiler, jz_arena_alloc(&program->arena, size));
  memset(program->functions, 0, size);
  program->function_count = source->function_count;
  program->main = source->main->index;
  if (compiler->debugs) {
    size = source->function_count * sizeof(jz_debug_function);
    program->debug_functions =
      jz_compile_require(compiler, jz_arena_alloc(&program->arena, size));
    memset(program->debug_functions, 0, size);
  }

  const jz_hir_function* function = source->functions;
  for (; function; function = function->next) {
    jz_compile_function(compiler, function);
  }
}

/* Apart from jz_compile, whose variables have to survive the longjmp */
static bool
jz_compile_guarded(jz_compiler* compiler, const jz_hir_program* source)
{
  if (setjmp(compiler->failure)) {
    return false;
  }

  jz_compile_program(compiler, source);
  return true;
}

bool
jz_compile(const jz_hir_program* source,
           jz_reporter* reporter,
           bool debugs,
           jz_program* program)
{
  jz_compiler compiler = {
    .program = program,
    .reporter = reporter,
    .debugs = debugs,
  };
  bool ok = jz_compile_guarded(&compiler, source);

  for (size_t i = 0; i < compiler.constant_count; ++i) {
    jz_value_clear(&compiler.constants[i]);
  }

  free(compiler.constants);
  free(compiler.locals);
  free(compiler.code);
  free(compiler.lines);
  free(compiler.scopes);
  free(compiler.debug_locals);
  return ok;
}
