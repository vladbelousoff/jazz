#include "jz_compile.h"

#include "jz_log.h"
#include "jz_memory.h"
#include "jz_value.h"

#include <setjmp.h>
#include <string.h>

#define JZ_CONSTANT_WINDOW 256

#define JZ_DEFERRED_FIELDS_MAX 16

typedef struct jz_loop
{
  size_t start;
  size_t break_count;
  int local_count;
  struct jz_loop* parent;
} jz_loop;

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
  bool owns_objects;
  jz_local* locals[JZ_MAX_REGISTERS];
  int local_count;
  jz_loop* loop;
  int loop_depth;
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
      return a.info == b.info;
    case JZ_TAG_ENUM:
      return a.info == b.info && a.index == b.index;
    case JZ_TAG_STRING: {
      bool equal;
      return jz_value_equal(a, b, &equal) && equal;
    }
    default:
      return false;
  }
}

static void
jz_emit_constant(jz_compiler* compiler,
                 uint32_t line,
                 int dest,
                 jz_value value)
{
  size_t count = compiler->constant_count;
  size_t first = count > JZ_CONSTANT_WINDOW ? count - JZ_CONSTANT_WINDOW : 0;
  for (size_t i = first; i < count; ++i) {
    if (jz_constant_same(compiler->constants[i], value)) {
      jz_value_clear(&value);
      jz_emit_abx(compiler, line, JZ_OP_LOAD_CONST, dest, i);
      return;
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
  jz_emit_abx(compiler, line, JZ_OP_LOAD_CONST, dest, count);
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
  local->uses_left = local->use_count;
  local->borrow_count = 0;
  local->loop_depth = compiler->loop_depth;
  compiler->locals[compiler->local_count++] = local;
}

static void
jz_clear_locals(jz_compiler* compiler, uint32_t line, int first)
{
  for (int i = compiler->local_count - 1; i >= first; --i) {
    const jz_local* local = compiler->locals[i];
    jz_emit_clear(compiler, line, local->type, local->reg);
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
 * a temporary register.
 */
typedef struct
{
  int reg;
  jz_local* local;
  const jz_type* type;
} jz_operand;

static jz_operand
jz_compile_operand(jz_compiler* compiler, const jz_expr* expr)
{
  if (expr->kind == JZ_EXPR_LOCAL) {
    --expr->local->uses_left;
    ++expr->local->borrow_count;
    return (jz_operand){expr->local->reg, expr->local, expr->type};
  }

  jz_operand operand = {jz_alloc_register(compiler), NULL, expr->type};
  jz_compile_expr(compiler, expr, operand.reg);
  return operand;
}

static void
jz_finish_operand(jz_compiler* compiler, uint32_t line, jz_operand operand)
{
  if (operand.local) {
    --operand.local->borrow_count;
  } else {
    jz_emit_clear(compiler, line, operand.type, operand.reg);
  }
}

static void
jz_compile_local(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  jz_local* local = expr->local;
  --local->uses_left;

  /*
   * Moving on the last use keeps the count at 1, which lets updates change the
   * object in place. In a loop the same code can run again.
   */
  bool last = local->uses_left == 0 && local->borrow_count == 0
           && local->loop_depth == compiler->loop_depth;
  jz_opcode op =
    last && jz_type_is_counted(local->type) ? JZ_OP_MOVE : JZ_OP_COPY;
  jz_emit_abc(compiler, expr->line, op, dest, local->reg, 0);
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
      return is_float ? JZ_OP_LT_F32 : JZ_OP_LT_I32;
    case JZ_BINARY_LE:
    case JZ_BINARY_GE:
      return is_float ? JZ_OP_LE_F32 : JZ_OP_LE_I32;
    default:
      return is_float ? JZ_OP_EQ_F32 : JZ_OP_EQ_I32;
  }
}

static void
jz_compile_binary(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  jz_binary_op kind = expr->binary.op;
  const jz_type* type = expr->binary.lhs->type;
  bool is_equality = kind == JZ_BINARY_EQ || kind == JZ_BINARY_NE;
  bool is_number = type == expr->binary.rhs->type
                && (type->kind == JZ_TYPE_INT || type->kind == JZ_TYPE_FLOAT);
  jz_opcode op = is_equality && !is_number
                 ? JZ_OP_EQ
                 : jz_arithmetic_opcode(kind, type);

  int top = compiler->top;
  jz_operand lhs = jz_compile_operand(compiler, expr->binary.lhs);
  jz_operand rhs = jz_compile_operand(compiler, expr->binary.rhs);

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
  jz_compile_expr(compiler, expr->binary.rhs, dest);
  jz_patch_jump(compiler, end);
}

static void
jz_compile_access(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  int top = compiler->top;
  if (expr->kind == JZ_EXPR_FIELD) {
    jz_operand object = jz_compile_operand(compiler, expr->field.object);
    jz_emit_abc(compiler, expr->line, JZ_OP_GET_FIELD, dest, object.reg,
                (int)expr->field.field);
    jz_finish_operand(compiler, expr->line, object);
  } else {
    bool is_dict = expr->index.object->type->kind == JZ_TYPE_DICT;
    jz_operand object = jz_compile_operand(compiler, expr->index.object);
    jz_operand index = jz_compile_operand(compiler, expr->index.index);
    jz_emit_abc(compiler, expr->line, is_dict ? JZ_OP_GET_KEY : JZ_OP_GET_ITEM,
                dest, object.reg, index.reg);
    jz_finish_operand(compiler, expr->line, index);
    jz_finish_operand(compiler, expr->line, object);
  }
  compiler->top = top;
}

/*
 * The arguments go into consecutive registers at the top, where they become
 * the first registers of the called function. The result replaces the first.
 */
static void
jz_compile_call(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  int top = compiler->top;
  jz_operand callee = {0};
  if (!expr->call.function) {
    callee = jz_compile_operand(compiler, expr->call.callee);
  }

  int window = dest == compiler->top - 1 ? dest : jz_alloc_register(compiler);

  bool in_order = true;
  for (size_t i = 0; i < expr->call.arg_count; ++i) {
    in_order &= expr->call.args[i].slot == i;
  }
  for (size_t i = 1; i < expr->call.arg_count && !in_order; ++i) {
    jz_alloc_register(compiler);
  }

  for (size_t i = 0; i < expr->call.arg_count; ++i) {
    const jz_call_arg* arg = &expr->call.args[i];
    if (in_order && i > 0) {
      jz_alloc_register(compiler);
    }
    jz_compile_expr(compiler, arg->value, window + (int)arg->slot);
  }

  if (expr->call.function) {
    jz_emit_abx(compiler, expr->line, JZ_OP_CALL, window,
                expr->call.function->index);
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

static void
jz_compile_struct(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  const jz_expr* base = expr->structure.base;
  const jz_field_init* inits = expr->structure.inits;
  size_t count = expr->structure.init_count;
  int top = compiler->top;

  /*
   * Reading a local has no side effects. Doing it after the new values, which
   * often use it too, is what makes it the last use.
   */
  bool deferred = base && base->kind == JZ_EXPR_LOCAL
               && count <= JZ_DEFERRED_FIELDS_MAX;
  if (deferred) {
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
      jz_operand other = jz_compile_operand(compiler, items[i].value);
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
jz_compile_expr(jz_compiler* compiler, const jz_expr* expr, int dest)
{
  if (jz_type_is_counted(expr->type)) {
    compiler->owns_objects = true;
  }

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
      if (expr->i32 >= INT16_MIN && expr->i32 <= INT16_MAX) {
        jz_emit_abx(compiler, expr->line, JZ_OP_LOAD_INT, dest,
                    (uint16_t)(int16_t)expr->i32);
      } else {
        jz_emit_constant(compiler, expr->line, dest, jz_int(expr->i32));
      }
      break;
    case JZ_EXPR_FLOAT:
      jz_emit_constant(compiler, expr->line, dest, jz_float(expr->f32));
      break;
    case JZ_EXPR_STRING: {
      jz_value value;
      if (!jz_new_string(expr->string, strlen(expr->string), &value)) {
        jz_compile_fail(compiler, "Out of memory");
      }
      jz_emit_constant(compiler, expr->line, dest, value);
      break;
    }
    case JZ_EXPR_ENUM: {
      const jz_type* type = expr->type->kind == JZ_TYPE_OPTIONAL
                            ? expr->type->element
                            : expr->type;
      jz_value value = {
        .tag = JZ_TAG_ENUM,
        .index = (uint32_t)expr->member,
        .info = type->enum_info,
      };
      jz_emit_constant(compiler, expr->line, dest, value);
      break;
    }
    case JZ_EXPR_FUNCTION: {
      jz_value value = {
        .tag = JZ_TAG_FUNCTION,
        .info = &compiler->program->functions[expr->function->index],
      };
      jz_emit_constant(compiler, expr->line, dest, value);
      break;
    }
    case JZ_EXPR_LOCAL:
      jz_compile_local(compiler, expr, dest);
      break;
    case JZ_EXPR_GLOBAL:
      jz_emit_abx(compiler, expr->line, JZ_OP_GET_GLOBAL, dest, expr->global);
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
  jz_compile_statements(compiler, body);
  jz_clear_locals(compiler, line, local_count);
  compiler->local_count = local_count;
  compiler->top = top;
}

static size_t
jz_compile_condition(jz_compiler* compiler, const jz_stmt* stmt)
{
  int top = compiler->top;
  jz_operand condition = jz_compile_operand(compiler, stmt->value);
  size_t jump =
    jz_emit_jump(compiler, stmt->line, JZ_OP_JUMP_FALSE, condition.reg);
  jz_finish_operand(compiler, stmt->line, condition);
  compiler->top = top;
  return jump;
}

static void
jz_compile_if(jz_compiler* compiler, const jz_stmt* stmt)
{
  size_t skip = jz_compile_condition(compiler, stmt);
  jz_compile_block(compiler, stmt->line, stmt->body);
  if (!stmt->otherwise) {
    jz_patch_jump(compiler, skip);
    return;
  }

  size_t end = jz_emit_jump(compiler, stmt->line, JZ_OP_JUMP, 0);
  jz_patch_jump(compiler, skip);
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
  ++compiler->loop_depth;
}

static void
jz_end_loop(jz_compiler* compiler, uint32_t line)
{
  jz_loop* loop = compiler->loop;
  size_t jump = jz_emit_jump(compiler, line, JZ_OP_JUMP, 0);
  jz_patch_jump_to(compiler, jump, loop->start);

  while (compiler->break_count > loop->break_count) {
    jz_patch_jump(compiler, compiler->breaks[--compiler->break_count]);
  }

  compiler->loop = loop->parent;
  --compiler->loop_depth;
}

static void
jz_compile_while(jz_compiler* compiler, const jz_stmt* stmt)
{
  jz_loop loop;
  jz_begin_loop(compiler, &loop);

  bool forever = stmt->value->kind == JZ_EXPR_BOOL && stmt->value->boolean;
  size_t skip = forever ? 0 : jz_compile_condition(compiler, stmt);
  jz_compile_block(compiler, stmt->line, stmt->body);
  jz_end_loop(compiler, stmt->line);

  if (!forever) {
    jz_patch_jump(compiler, skip);
  }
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

  jz_loop loop;
  jz_begin_loop(compiler, &loop);
  size_t skip = jz_emit_jump(compiler, stmt->line, JZ_OP_NEXT, array);
  jz_add_local(compiler, stmt->local, item);
  jz_compile_block(compiler, stmt->line, stmt->body);
  jz_clear_locals(compiler, stmt->line, local_count);
  compiler->local_count = local_count;
  jz_end_loop(compiler, stmt->line);

  jz_patch_jump(compiler, skip);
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
      jz_emit_abx(compiler, stmt->line, JZ_OP_SET_GLOBAL, value, stmt->global);
      break;
    }
    case JZ_STMT_RETURN:
      if (stmt->value) {
        jz_operand value = jz_compile_operand(compiler, stmt->value);
        jz_emit_abc(compiler, stmt->line, JZ_OP_RETURN, value.reg, 0, 0);
        if (value.local) {
          --value.local->borrow_count;
        }
      } else {
        jz_emit_abc(compiler, stmt->line, JZ_OP_RETURN_VOID, 0, 0, 0);
      }
      break;
    case JZ_STMT_IF:
      jz_compile_if(compiler, stmt);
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
  function->file = source->file;
  function->type = source->type;
  function->external = source->external;
  function->param_count = source->param_count;

  compiler->source = source;
  if (source->param_count > JZ_MAX_REGISTERS) {
    jz_compile_fail(compiler, "It has more than 256 parameters");
  }

  if (source->external) {
    function->register_count = source->param_count ? source->param_count : 1;
    return;
  }

  compiler->code_count = 0;
  compiler->constant_count = 0;
  compiler->top = 0;
  compiler->register_count = 1;
  compiler->owns_objects = false;
  compiler->local_count = 0;

  for (size_t i = 0; i < source->param_count; ++i) {
    jz_local* param = &source->params[i];
    compiler->owns_objects |= jz_type_is_counted(param->type);
    jz_add_local(compiler, param, jz_alloc_register(compiler));
  }

  jz_compile_statements(compiler, source->body);
  jz_emit_abc(compiler, source->line, JZ_OP_RETURN_VOID, 0, 0, 0);

  function->register_count = (size_t)compiler->register_count;
  function->owns_objects = compiler->owns_objects;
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
