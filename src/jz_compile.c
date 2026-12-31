#include "jz_compile.h"

#include "jz_liveness.h"
#include "jz_log.h"
#include "jz_memory.h"
#include "jz_value.h"

#include <setjmp.h>
#include <string.h>

#define JZ_CONSTANT_WINDOW 256

typedef struct jz_loop
{
  size_t start;
  size_t break_count;
  int local_count;
  struct jz_loop* parent;
} jz_loop;

/* Code that doesn't always run together with the code around it */
typedef struct jz_region
{
  uint32_t id;
  struct jz_region* parent;
} jz_region;

/*
 * Jumps to the same place that is not known yet. Each one holds the distance
 * to the one before it, or zero.
 */
typedef struct
{
  size_t last;
  bool any;
} jz_jumps;

typedef struct
{
  jz_program* program;
  jmp_buf failure;

  const jz_hir_function* source;
  jz_instruction* code;
  uint32_t* lines;
  size_t code_count;
  size_t code_capacity;
  jz_value* constants;
  size_t constant_count;
  size_t constant_capacity;
  int top;
  int register_count;
  jz_local* locals[JZ_MAX_REGISTERS];
  int local_count;
  jz_loop* loop;
  jz_region region;
  uint32_t region_count;
  size_t* breaks; /* Jumps out of the open loops, the innermost come last */
  size_t break_count;
  size_t break_capacity;
} jz_compiler;

static _Noreturn void
jz_compile_fail(jz_compiler* compiler, const char* reason)
{
  const jz_hir_function* source = compiler->source;
  jz_log(JZ_LOG_ERR, "Can't compile `%s` at line %u%s%s: %s",
         source->name, source->line, source->file ? " of " : "",
         source->file ? source->file : "", reason);
  longjmp(compiler->failure, 1);
}

static void
jz_compile_grow(jz_compiler* compiler, void** items, size_t count, size_t size)
{
  void* grown = count > SIZE_MAX / size ? NULL
                                        : jz_realloc(*items, count * size);
  if (!grown) {
    jz_compile_fail(compiler, "Out of memory");
  }

  *items = grown;
}

static void
jz_emit(jz_compiler* compiler, uint32_t line, jz_instruction instruction)
{
  if (compiler->code_count == compiler->code_capacity) {
    size_t capacity =
      compiler->code_capacity ? compiler->code_capacity * 2 : 64;
    jz_compile_grow(compiler, (void**)&compiler->code, capacity,
                    sizeof(*compiler->code));
    jz_compile_grow(compiler, (void**)&compiler->lines, capacity,
                    sizeof(*compiler->lines));
    compiler->code_capacity = capacity;
  }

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

  jz_emit(compiler, line, jz_encode_abx(op, (unsigned)a, (unsigned)bx));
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
  if (offset < INT16_MIN || offset > INT16_MAX) {
    jz_compile_fail(compiler, "The function is too large");
  }

  jz_instruction code = compiler->code[jump];
  compiler->code[jump] = jz_encode_abx(jz_decode_op(code), jz_decode_a(code),
                                       (uint16_t)(int16_t)offset);
}

static void
jz_patch_jump(jz_compiler* compiler, size_t jump)
{
  jz_patch_jump_to(compiler, jump, compiler->code_count);
}

static void
jz_emit_jump_into(jz_compiler* compiler,
                  uint32_t line,
                  jz_opcode op,
                  int a,
                  jz_jumps* jumps)
{
  size_t distance = jumps->any ? compiler->code_count - jumps->last : 0;
  if (distance > UINT16_MAX) {
    jz_compile_fail(compiler, "The function is too large");
  }

  *jumps = (jz_jumps){.last = compiler->code_count, .any = true};
  jz_emit_abx(compiler, line, op, a, distance);
}

static void
jz_patch_jumps(jz_compiler* compiler, jz_jumps jumps)
{
  size_t distance = jumps.any ? 1 : 0;
  for (size_t jump = jumps.last; distance > 0; jump -= distance) {
    distance = jz_decode_bx(compiler->code[jump]);
    jz_patch_jump(compiler, jump);
  }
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

  if (count == compiler->constant_capacity) {
    size_t capacity = count ? count * 2 : 16;
    void* grown = jz_realloc(compiler->constants, capacity * sizeof(jz_value));
    if (!grown) {
      jz_value_clear(&value);
      jz_compile_fail(compiler, "Out of memory");
    }
    compiler->constants = grown;
    compiler->constant_capacity = capacity;
  }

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

static void
jz_emit_int(jz_compiler* compiler, uint32_t line, int dest, int32_t value)
{
  if (value >= INT16_MIN && value <= INT16_MAX) {
    jz_emit_abx(compiler, line, JZ_OP_LOAD_INT, dest,
                (uint16_t)(int16_t)value);
  } else {
    jz_emit_constant(compiler, line, dest, jz_int(value));
  }
}

static int
jz_alloc_register(jz_compiler* compiler)
{
  if (compiler->top == JZ_MAX_REGISTERS) {
    jz_compile_fail(compiler, "It needs more than 256 registers");
  }

  int reg = compiler->top++;
  if (compiler->top > compiler->register_count) {
    compiler->register_count = compiler->top;
  }

  return reg;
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

static void
jz_add_local(jz_compiler* compiler, jz_local* local, int reg)
{
  local->reg = (uint8_t)reg;
  local->borrow_count = 0;
  local->moved_in = 0;
  compiler->locals[compiler->local_count++] = local;
}

/*
 * Whether an earlier instruction on every way to this place moved it. That is
 * never certain with assignments, a later one can come first in a loop.
 */
static bool
jz_is_moved(const jz_compiler* compiler, const jz_local* local)
{
  if (local->moved_in == 0 || local->is_assigned) {
    return false;
  }

  for (const jz_region* region = &compiler->region; region;
       region = region->parent) {
    if (region->id == local->moved_in) {
      return true;
    }
  }

  return false;
}

static void
jz_clear_local(jz_compiler* compiler, uint32_t line, const jz_local* local)
{
  if (!jz_is_moved(compiler, local)) {
    jz_emit_clear(compiler, line, local->type, local->reg);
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
jz_clear_frame(jz_compiler* compiler, uint32_t line, const jz_local* result)
{
  for (int i = 0; i < compiler->local_count; ++i) {
    if (compiler->locals[i] != result) {
      jz_clear_local(compiler, line, compiler->locals[i]);
    }
  }
}

/*
 * Puts the value into dest, which must be a register that is not in use. An
 * object in dest then belongs to it.
 */
static void
jz_compile_expr(jz_compiler* compiler, const jz_expr* expr, int dest);

/*
 * A value to read from. Locals are read in place, and everything else goes to
 * a temporary register. The local is the one that keeps the value alive.
 */
typedef struct
{
  int reg;
  bool owned;
  jz_local* local;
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

static jz_operand
jz_compile_operand(jz_compiler* compiler, const jz_expr* expr)
{
  if (expr->kind == JZ_EXPR_LOCAL) {
    ++expr->local->borrow_count;
    return (jz_operand){expr->local->reg, false, expr->local, expr->type};
  }

  jz_operand operand = {jz_alloc_register(compiler), true, NULL, expr->type};
  jz_compile_expr(compiler, expr, operand.reg);
  return operand;
}

static void
jz_finish_operand(jz_compiler* compiler, uint32_t line, jz_operand operand)
{
  if (operand.local) {
    --operand.local->borrow_count;
  }
  if (operand.owned) {
    jz_emit_clear(compiler, line, operand.type, operand.reg);
  }
}

/*
 * The same for instructions that know the type of the operand. They can read
 * what belongs to a local or a global without counting the reference: a local
 * can't move while something is borrowed from it, and neither can a global that
 * is never assigned. Others can change in a function that the expression calls.
 */
static jz_operand
jz_compile_borrowed(jz_compiler* compiler, const jz_expr* expr)
{
  if (!jz_type_is_counted(expr->type)) {
    return jz_compile_operand(compiler, expr);
  }

  if (expr->kind == JZ_EXPR_STRING) {
    int reg = jz_alloc_register(compiler);
    size_t constant = jz_add_constant(compiler, jz_new_text(compiler, expr));
    jz_emit_abx(compiler, expr->line, JZ_OP_BORROW_CONST, reg, constant);
    return (jz_operand){reg, false, NULL, expr->type};
  }

  if (expr->kind == JZ_EXPR_GLOBAL && !expr->global->is_assigned) {
    int reg = jz_alloc_register(compiler);
    jz_emit_abx(compiler, expr->line, JZ_OP_BORROW_GLOBAL, reg,
                expr->global->index);
    return (jz_operand){reg, false, NULL, expr->type};
  }

  bool is_field = expr->kind == JZ_EXPR_FIELD;
  bool is_item = expr->kind == JZ_EXPR_INDEX
              && expr->index.object->type->kind == JZ_TYPE_ARRAY;
  if (!is_field && !is_item) {
    return jz_compile_operand(compiler, expr);
  }

  int reg = jz_alloc_register(compiler);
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

  jz_emit_abc(compiler, expr->line, op, reg, object.reg, c);
  compiler->top = top;
  if (object.owned) {
    jz_finish_operand(compiler, expr->line, object);
    return (jz_operand){reg, true, NULL, expr->type};
  }

  return (jz_operand){reg, false, object.local, expr->type};
}

static void
jz_compile_local(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  jz_local* local = expr->local;
  /*
   * Moving on the last use keeps the count at 1, which lets updates change the
   * object in place.
   */
  bool last = expr->is_last_use && local->borrow_count == 0;
  jz_opcode op =
    last && jz_type_is_counted(local->type) ? JZ_OP_MOVE : JZ_OP_COPY;
  if (op == JZ_OP_MOVE) {
    local->moved_in = compiler->region.id;
  }
  jz_emit_abc(compiler, expr->line, op, dest, local->reg, 0);
}

static void
jz_compile_unary(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  bool is_float = expr->operand->type->kind == JZ_TYPE_FLOAT;
  if (expr->kind == JZ_EXPR_NEGATE) {
    if (expr->operand->kind == JZ_EXPR_INT) {
      jz_emit_int(compiler, expr->line, dest,
                  (int32_t)(0 - (uint32_t)expr->operand->i32));
      return;
    }
    if (expr->operand->kind == JZ_EXPR_FLOAT) {
      jz_emit_constant(compiler, expr->line, dest,
                       jz_float(-expr->operand->f32));
      return;
    }
  }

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
      return is_float ? JZ_OP_LT_F32 : JZ_OP_LT_I32;
    case JZ_BINARY_LE:
    case JZ_BINARY_GE:
      return is_float ? JZ_OP_LE_F32 : JZ_OP_LE_I32;
    default:
      return is_float ? JZ_OP_EQ_F32 : JZ_OP_EQ_I32;
  }
}

/* Finds integers that fit into C */
static bool
jz_small_int(const jz_expr* expr, int* out)
{
  bool negative = expr->kind == JZ_EXPR_NEGATE;
  const jz_expr* literal = negative ? expr->operand : expr;
  if (literal->kind != JZ_EXPR_INT || literal->i32 < 0
      || literal->i32 > INT8_MAX) {
    return false;
  }

  *out = negative ? -literal->i32 : literal->i32;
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
                       right ? lhs : expr->binary.rhs, (uint8_t)(int8_t)value);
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
  if (index > UINT8_MAX) {
    return false;
  }

  jz_emit_with_operand(
    compiler, expr->line,
    kind == JZ_BINARY_MUL ? JZ_OP_MUL_CONST : JZ_OP_ADD_CONST, dest,
    right ? lhs : rhs, (int)index);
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
              && lhs->local->borrow_count == 0;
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

static jz_opcode
jz_equality_opcode(const jz_expr* expr)
{
  const jz_type* type = expr->binary.lhs->type;
  if (type == expr->binary.rhs->type) {
    if (type->kind == JZ_TYPE_STRING) {
      return JZ_OP_EQ_STRING;
    }
    if (type->kind == JZ_TYPE_ENUM && !type->enum_info->has_values) {
      return JZ_OP_EQ_SAME;
    }
  }

  return JZ_OP_EQ;
}

static void
jz_compile_binary(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  jz_binary_op kind = expr->binary.op;
  const jz_type* type = expr->binary.lhs->type;
  bool is_equality = kind == JZ_BINARY_EQ || kind == JZ_BINARY_NE;
  jz_opcode op = is_equality && !jz_is_number(expr)
                 ? jz_equality_opcode(expr)
                 : jz_arithmetic_opcode(kind, type);

  if ((type->kind == JZ_TYPE_INT && !is_equality
       && jz_compile_int_immediate(compiler, expr, dest))
      || (type->kind == JZ_TYPE_FLOAT && !is_equality
          && jz_compile_float_constant(compiler, expr, dest))
      || (op == JZ_OP_ADD_STRING
          && jz_compile_string_append(compiler, expr, dest))) {
    return;
  }

  /* Comparing any two values needs their tags */
  bool typed = op == JZ_OP_ADD_STRING || op == JZ_OP_EQ_STRING;
  int top = compiler->top;
  jz_operand lhs = typed ? jz_compile_borrowed(compiler, expr->binary.lhs)
                         : jz_compile_operand(compiler, expr->binary.lhs);
  jz_operand rhs = typed ? jz_compile_borrowed(compiler, expr->binary.rhs)
                         : jz_compile_operand(compiler, expr->binary.rhs);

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
  jz_compile_expr(compiler, expr->binary.rhs, dest);
  compiler->region = parent;
  jz_patch_jump(compiler, end);
}

static void
jz_compile_access(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  int top = compiler->top;
  if (expr->kind == JZ_EXPR_FIELD) {
    if (expr->field.can_take && jz_type_is_counted(expr->type)
        && expr->field.object->local->borrow_count == 0) {
      jz_emit_abc(compiler, expr->line, JZ_OP_TAKE_FIELD, dest,
                  expr->field.object->local->reg, (int)expr->field.field);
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
      if (constant <= UINT8_MAX) {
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

/* The arguments go into consecutive registers, which start at the top */
static void
jz_compile_args_at(jz_compiler* compiler, const jz_expr* expr, int first)
{
  int count = (int)expr->call.arg_count;
  bool in_order = true;
  for (int i = 0; i < count; ++i) {
    in_order &= expr->call.args[i].slot == (size_t)i;
  }

  for (int i = 0; i < count; ++i) {
    const jz_call_arg* arg = &expr->call.args[i];
    jz_alloc_until(compiler, first + (in_order ? i + 1 : count));
    jz_compile_expr(compiler, arg->value, first + (int)arg->slot);
  }
}

/*
 * The arguments become the first registers of the called function. The result
 * replaces the first. Returns that register.
 */
static int
jz_compile_args(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  int window = dest == compiler->top - 1 ? dest : jz_alloc_register(compiler);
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

static void
jz_compile_call(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  int top = compiler->top;
  jz_operand callee = {0};
  if (!expr->call.function) {
    callee = jz_compile_operand(compiler, expr->call.callee);
  }
  int window = jz_compile_args(compiler, expr, dest);

  if (expr->call.function) {
    jz_emit_abx(compiler, expr->line,
                expr->call.function->external ? JZ_OP_CALL_EXTERNAL
                                              : JZ_OP_CALL,
                window, expr->call.function->index);
  } else {
    jz_emit_abc(compiler, expr->line, JZ_OP_CALL_VALUE, window, callee.reg, 0);
    jz_finish_operand(compiler, expr->line, callee);
  }

  if (window != dest) {
    jz_emit_abc(compiler, expr->line, JZ_OP_MOVE, dest, window, 0);
  }
  compiler->top = top;
}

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
      || count != expr->type->struct_info->field_count) {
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
    jz_compile_expr(compiler, inits[i].value, window + 1 + inits[i].path[0]);
  }

  jz_emit_abx(compiler, expr->line, JZ_OP_MAKE_STRUCT, window,
              expr->type->struct_info->index);
  if (window != dest) {
    jz_emit_abc(compiler, expr->line, JZ_OP_MOVE, dest, window, 0);
  }
  compiler->top = top;
  return true;
}

static void
jz_compile_struct(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  const jz_expr* base = expr->structure.base;
  const jz_field_init* inits = expr->structure.inits;
  size_t count = expr->structure.init_count;
  int top = compiler->top;

  if (jz_is_deferred_update(expr)) {
    for (size_t i = 0; i < count; ++i) {
      jz_compile_expr(compiler, inits[i].value, jz_alloc_register(compiler));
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
    jz_compile_expr(compiler, inits[i].value, value);
    jz_compile_set_field(compiler, expr->line, &inits[i], dest, value);
    compiler->top = top;
  }
}

static void
jz_compile_collection(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  bool is_dict = expr->kind == JZ_EXPR_DICT;
  const jz_collection_item* items = expr->collection.items;
  size_t count = expr->collection.item_count;
  size_t i = 0;

  if (count > 0 && items[0].spread) {
    jz_compile_expr(compiler, items[0].value, dest);
    i = 1;
  } else if (is_dict) {
    jz_emit_abc(compiler, expr->line, JZ_OP_NEW_DICT, dest, 0, 0);
  } else {
    size_t capacity = count < INT16_MAX ? count : INT16_MAX;
    jz_emit_abx(compiler, expr->line, JZ_OP_NEW_ARRAY, dest, capacity);
  }

  int top = compiler->top;
  for (; i < count; ++i) {
    if (items[i].spread) {
      jz_operand other = jz_compile_borrowed(compiler, items[i].value);
      jz_emit_abc(compiler, items[i].value->line,
                  is_dict ? JZ_OP_EXTEND_DICT : JZ_OP_EXTEND,
                  dest, other.reg, 0);
      jz_finish_operand(compiler, items[i].value->line, other);
    } else if (is_dict) {
      int key = jz_alloc_register(compiler);
      jz_compile_expr(compiler, items[i].key, key);
      int value = jz_alloc_register(compiler);
      jz_compile_expr(compiler, items[i].value, value);
      jz_emit_abc(compiler, items[i].key->line, JZ_OP_SET_KEY,
                  dest, key, value);
    } else {
      int value = jz_alloc_register(compiler);
      jz_compile_expr(compiler, items[i].value, value);
      jz_emit_abc(compiler, items[i].value->line, JZ_OP_APPEND,
                  dest, value, 0);
    }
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
    jz_compile_expr(compiler, expr->closure.captures[i],
                    jz_alloc_register(compiler));
  }

  jz_emit_abx(compiler, expr->line, JZ_OP_CLOSURE, window, function->index);
  if (window != dest) {
    jz_emit_abc(compiler, expr->line, JZ_OP_MOVE, dest, window, 0);
  }
  compiler->top = top;
}

/* The arms that are blocks don't need the register */
static void
jz_compile_match(jz_compiler* compiler, const jz_match* match, int dest);

static void
jz_compile_expr(jz_compiler* compiler, const jz_expr* expr, int dest)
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
      jz_emit_int(compiler, expr->line, dest, expr->i32);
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
      jz_emit_abx(compiler, expr->line, JZ_OP_GET_GLOBAL, dest,
                  expr->global->index);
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
      jz_compile_short_circuit(compiler, expr, dest);
      break;
    case JZ_EXPR_FIELD:
    case JZ_EXPR_INDEX:
      jz_compile_access(compiler, expr, dest);
      break;
    case JZ_EXPR_CALL:
      jz_compile_call(compiler, expr, dest);
      break;
    case JZ_EXPR_MATCH:
      jz_compile_match(compiler, expr->match, dest);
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

/* The subject is in the last register, and the arm removes it */
static void
jz_compile_arm(jz_compiler* compiler,
               const jz_match* match,
               const jz_match_arm* arm,
               int dest)
{
  int top = compiler->top;
  int local_count = compiler->local_count;
  jz_region parent;
  compiler->region = jz_enter_region(compiler, &parent);

  if (arm->kind == JZ_PATTERN_WILDCARD) {
    jz_emit_clear(compiler, arm->line, match->subject->type, top - 1);
  } else if (arm->member && arm->member->value_count > 0) {
    jz_emit_abc(compiler, arm->line, JZ_OP_UNPACK, top - 1, 0, 0);
    for (size_t i = 0; i < arm->member->value_count; ++i) {
      int reg = jz_alloc_register(compiler);
      if (arm->locals[i]) {
        jz_add_local(compiler, arm->locals[i], reg);
      } else {
        jz_emit_clear(compiler, arm->line, arm->member->value_types[i], reg);
      }
    }
  }

  if (arm->value) {
    jz_compile_expr(compiler, arm->value, dest);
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
jz_compile_match(jz_compiler* compiler, const jz_match* match, int dest)
{
  uint32_t line = match->subject->line;
  const jz_type* type = match->subject->type;
  bool is_optional = type->kind == JZ_TYPE_OPTIONAL;
  const jz_enum_info* info =
    is_optional ? type->element->enum_info : type->enum_info;

  int top = compiler->top;
  int subject = jz_alloc_register(compiler);
  jz_compile_expr(compiler, match->subject, subject);
  jz_emit_abx(compiler, line, JZ_OP_SWITCH, subject, info->member_count);

  size_t table = compiler->code_count;
  size_t count = info->member_count + (is_optional ? 1 : 0);
  for (size_t i = 0; i < count; ++i) {
    jz_emit_jump(compiler, line, JZ_OP_JUMP, 0);
  }

  jz_jumps end = {0};
  for (size_t i = 0; i < match->arm_count; ++i) {
    const jz_match_arm* arm = &match->arms[i];
    if (arm->kind != JZ_PATTERN_WILDCARD) {
      jz_patch_jump(compiler, table + jz_pattern_index(info, arm));
    }
    for (size_t j = 0; arm->kind == JZ_PATTERN_WILDCARD && j < count; ++j) {
      if (jz_needs_wildcard(match, info, j)) {
        jz_patch_jump(compiler, table + j);
      }
    }
    jz_compile_arm(compiler, match, arm, dest);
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
                jz_jumps* jumps)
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
  bool is_equality = kind == JZ_BINARY_EQ || kind == JZ_BINARY_NE;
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
                         (uint8_t)(int8_t)value);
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

/* Jumps when the condition is `when`, and continues otherwise */
static void
jz_compile_branch(jz_compiler* compiler,
                  const jz_expr* expr,
                  bool when,
                  jz_jumps* jumps)
{
  if (expr->kind == JZ_EXPR_NOT) {
    jz_compile_branch(compiler, expr->operand, !when, jumps);
    return;
  }

  if (expr->kind == JZ_EXPR_AND || expr->kind == JZ_EXPR_OR) {
    /* The value of the left side that makes the right side irrelevant */
    bool decisive = expr->kind == JZ_EXPR_OR;
    jz_jumps skips = {0};
    jz_compile_branch(compiler, expr->binary.lhs, decisive,
                      decisive == when ? jumps : &skips);
    jz_region parent;
    compiler->region = jz_enter_region(compiler, &parent);
    jz_compile_branch(compiler, expr->binary.rhs, when, jumps);
    compiler->region = parent;
    jz_patch_jumps(compiler, skips);
    return;
  }

  if (jz_compile_test(compiler, expr, when, jumps)) {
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
  jz_jumps skip = {0};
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
    .start = compiler->code_count,
    .break_count = compiler->break_count,
    .local_count = compiler->local_count,
    .parent = compiler->loop,
  };
  compiler->loop = loop;
}

static void
jz_end_loop(jz_compiler* compiler)
{
  jz_loop* loop = compiler->loop;

  while (compiler->break_count > loop->break_count) {
    jz_patch_jump(compiler, compiler->breaks[--compiler->break_count]);
  }

  compiler->loop = loop->parent;
}

static void
jz_compile_while(jz_compiler* compiler, const jz_stmt* stmt)
{
  jz_loop loop;
  jz_begin_loop(compiler, &loop);

  bool forever = stmt->value->kind == JZ_EXPR_BOOL && stmt->value->boolean;
  jz_jumps skip = {0};
  if (!forever) {
    jz_compile_branch(compiler, stmt->value, false, &skip);
  }
  jz_compile_block(compiler, stmt->line, stmt->body);
  size_t repeat = jz_emit_jump(compiler, stmt->line, JZ_OP_JUMP, 0);
  jz_patch_jump_to(compiler, repeat, loop.start);
  jz_end_loop(compiler);
  jz_patch_jumps(compiler, skip);
}

static void
jz_compile_for(jz_compiler* compiler, const jz_stmt* stmt)
{
  int top = compiler->top;
  int local_count = compiler->local_count;
  int array = jz_alloc_register(compiler);
  int index = jz_alloc_register(compiler);
  int item = jz_alloc_register(compiler);
  jz_compile_expr(compiler, stmt->value, array);
  jz_emit_abx(compiler, stmt->line, JZ_OP_LOAD_INT, index, 0);

  /* A `return` inside the loop has to release the array */
  jz_local hidden = {.type = stmt->value->type};
  jz_add_local(compiler, &hidden, array);

  jz_loop loop;
  jz_begin_loop(compiler, &loop);
  size_t skip = jz_emit_jump(compiler, stmt->line, JZ_OP_NEXT, array);
  size_t start = compiler->code_count;
  jz_region parent;
  compiler->region = jz_enter_region(compiler, &parent);
  jz_add_local(compiler, stmt->local, item);
  jz_compile_block(compiler, stmt->line, stmt->body);
  jz_clear_locals(compiler, stmt->line, loop.local_count);
  compiler->region = parent;
  size_t repeat = jz_emit_jump(compiler, stmt->line, JZ_OP_LOOP, array);
  jz_patch_jump_to(compiler, repeat, start);
  jz_patch_jump(compiler, skip);
  jz_end_loop(compiler);

  compiler->local_count = local_count;
  jz_emit_clear(compiler, stmt->line, stmt->value->type, array);
  compiler->top = top;
}

static void
jz_compile_jump_out(jz_compiler* compiler, const jz_stmt* stmt)
{
  jz_loop* loop = compiler->loop;
  jz_clear_locals(compiler, stmt->line, loop->local_count);
  size_t jump = jz_emit_jump(compiler, stmt->line, JZ_OP_JUMP, 0);
  if (stmt->kind == JZ_STMT_CONTINUE) {
    jz_patch_jump_to(compiler, jump, loop->start);
    return;
  }

  if (compiler->break_count == compiler->break_capacity) {
    size_t capacity =
      compiler->break_capacity ? compiler->break_capacity * 2 : 8;
    jz_compile_grow(compiler, (void**)&compiler->breaks, capacity,
                    sizeof(*compiler->breaks));
    compiler->break_capacity = capacity;
  }
  compiler->breaks[compiler->break_count++] = jump;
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
  int window = jz_compile_args(compiler, expr, jz_alloc_register(compiler));
  jz_clear_frame(compiler, stmt->line, NULL);
  if (expr->call.function) {
    jz_emit_abx(compiler, expr->line, JZ_OP_TAIL_CALL, window,
                expr->call.function->index);
  } else {
    jz_emit_abc(compiler, expr->line, JZ_OP_TAIL_CALL_VALUE, window, callee, 0);
    jz_emit_abc(compiler, stmt->line, JZ_OP_RETURN, window, 0, 0);
  }

  return true;
}

static void
jz_compile_assign_local(jz_compiler* compiler, const jz_stmt* stmt)
{
  jz_local* local = stmt->local;
  const jz_expr* value = stmt->value;

  /* These can write to the register before they are done reading the local */
  bool is_early = value->kind == JZ_EXPR_AND || value->kind == JZ_EXPR_OR
               || value->kind == JZ_EXPR_COALESCE
               || value->kind == JZ_EXPR_CALL || value->kind == JZ_EXPR_MATCH;
  if (!is_early && !jz_type_is_counted(local->type)) {
    jz_compile_expr(compiler, value, local->reg);
    return;
  }

  int reg = jz_alloc_register(compiler);
  local->moved_in = 0;
  jz_compile_expr(compiler, value, reg);
  if (local->moved_in != compiler->region.id) {
    jz_emit_clear(compiler, stmt->line, local->type, local->reg);
  }
  jz_emit_abc(compiler, stmt->line, JZ_OP_MOVE, local->reg, reg, 0);
}

static void
jz_compile_assign_global(jz_compiler* compiler, const jz_stmt* stmt)
{
  int local_count = compiler->local_count;
  if (stmt->local) {
    int old = jz_alloc_register(compiler);
    jz_emit_abx(compiler, stmt->line, JZ_OP_TAKE_GLOBAL, old,
                stmt->global->index);
    jz_add_local(compiler, stmt->local, old);
  }

  int value = jz_alloc_register(compiler);
  jz_compile_expr(compiler, stmt->value, value);
  jz_clear_locals(compiler, stmt->line, local_count);
  jz_emit_abx(compiler, stmt->line, JZ_OP_ASSIGN_GLOBAL, value,
              stmt->global->index);
  compiler->local_count = local_count;
}

static void
jz_compile_statement(jz_compiler* compiler, const jz_stmt* stmt)
{
  int top = compiler->top;

  switch (stmt->kind) {
    case JZ_STMT_EXPRESSION: {
      int value = jz_alloc_register(compiler);
      jz_compile_expr(compiler, stmt->value, value);
      jz_emit_clear(compiler, stmt->line, stmt->value->type, value);
      break;
    }
    case JZ_STMT_LET_LOCAL: {
      int reg = jz_alloc_register(compiler);
      jz_compile_expr(compiler, stmt->value, reg);
      jz_add_local(compiler, stmt->local, reg);
      return;
    }
    case JZ_STMT_LET_GLOBAL: {
      int value = jz_alloc_register(compiler);
      jz_compile_expr(compiler, stmt->value, value);
      jz_emit_abx(compiler, stmt->line, JZ_OP_SET_GLOBAL, value,
                  stmt->global->index);
      break;
    }
    case JZ_STMT_ASSIGN_LOCAL:
      jz_compile_assign_local(compiler, stmt);
      break;
    case JZ_STMT_ASSIGN_GLOBAL:
      jz_compile_assign_global(compiler, stmt);
      break;
    case JZ_STMT_RETURN:
      if (stmt->value && jz_compile_tail_call(compiler, stmt)) {
        break;
      }
      if (stmt->value) {
        jz_operand value = jz_compile_operand(compiler, stmt->value);
        jz_clear_frame(compiler, stmt->line, value.local);
        jz_emit_abc(compiler, stmt->line, JZ_OP_RETURN, value.reg, 0, 0);
        if (value.local) {
          --value.local->borrow_count;
        }
      } else {
        jz_clear_frame(compiler, stmt->line, NULL);
        jz_emit_abc(compiler, stmt->line, JZ_OP_RETURN_VOID, 0, 0, 0);
      }
      break;
    case JZ_STMT_IF:
      jz_compile_if(compiler, stmt);
      break;
    case JZ_STMT_MATCH:
      jz_compile_match(compiler, stmt->match, top);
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

  void* kept = jz_arena_alloc(&compiler->program->arena, count * size);
  if (!kept) {
    jz_compile_fail(compiler, "Out of memory");
  }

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
  function->file = source->file;
  function->type = source->type;
  function->external = source->external;
  function->param_count = source->param_count;
  function->capture_count = source->capture_count;

  compiler->source = source;
  if (source->param_count > JZ_MAX_REGISTERS) {
    jz_compile_fail(compiler, "It has more than 256 parameters");
  }

  if (source->external) {
    function->register_count = source->param_count ? source->param_count : 1;
    return;
  }

  if (!jz_mark_last_uses(source)) {
    jz_compile_fail(compiler, "Out of memory");
  }

  compiler->code_count = 0;
  compiler->constant_count = 0;
  compiler->top = 0;
  compiler->register_count = 1;
  compiler->local_count = 0;
  compiler->region = (jz_region){.id = 1};
  compiler->region_count = 1;

  for (size_t i = 0; i < source->param_count; ++i) {
    jz_local* param = &source->params[i];
    jz_add_local(compiler, param, jz_alloc_register(compiler));
  }
  for (size_t i = 0; i < source->capture_count; ++i) {
    jz_add_local(compiler, source->captures[i], jz_alloc_register(compiler));
  }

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
  program->functions = jz_arena_alloc(&program->arena, size);
  if (!program->functions) {
    jz_compile_fail(compiler, "Out of memory");
  }

  memset(program->functions, 0, size);
  program->function_count = source->function_count;
  program->main = source->main->index;

  for (const jz_hir_function* function = source->functions; function;
       function = function->next) {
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
jz_compile(const jz_hir_program* source, jz_program* program)
{
  jz_compiler compiler = {.program = program};
  bool ok = jz_compile_guarded(&compiler, source);

  for (size_t i = 0; i < compiler.constant_count; ++i) {
    jz_value_clear(&compiler.constants[i]);
  }

  if (compiler.constants) {
    jz_free(compiler.constants);
  }
  if (compiler.code) {
    jz_free(compiler.code);
  }
  if (compiler.lines) {
    jz_free(compiler.lines);
  }
  if (compiler.breaks) {
    jz_free(compiler.breaks);
  }

  return ok;
}
