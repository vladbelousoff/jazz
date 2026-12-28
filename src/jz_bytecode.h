#pragma once

#include "jz.h"
#include "jz_arena.h"
#include "jz_types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/*
 * Instructions are 32 bits wide: the opcode, then A, B and C with 8 bits each.
 * Bx joins B and C, sBx is the same but signed. R is a register, K a constant
 * and G a global. Jumps are relative to the next instruction.
 *
 * A register that is not in use never holds an object. That is why most
 * instructions can overwrite A without looking at it.
 */
typedef enum
{
  JZ_OP_MOVE, /* R[A] = R[B], leaves null in R[B] */
  JZ_OP_COPY,
  JZ_OP_CLEAR,
  JZ_OP_LOAD_NULL,
  JZ_OP_LOAD_BOOL,
  JZ_OP_LOAD_INT,
  JZ_OP_LOAD_CONST,
  JZ_OP_GET_GLOBAL,
  JZ_OP_SET_GLOBAL, /* G[Bx] = R[A], moves */
  JZ_OP_ADD_I32,
  JZ_OP_SUB_I32,
  JZ_OP_MUL_I32,
  JZ_OP_DIV_I32,
  JZ_OP_MOD_I32,
  JZ_OP_ADD_F32,
  JZ_OP_SUB_F32,
  JZ_OP_MUL_F32,
  JZ_OP_DIV_F32,
  JZ_OP_MOD_F32,
  JZ_OP_ADD_STRING,
  JZ_OP_EQ_I32,
  JZ_OP_LT_I32,
  JZ_OP_LE_I32,
  JZ_OP_EQ_F32,
  JZ_OP_LT_F32,
  JZ_OP_LE_F32,
  JZ_OP_EQ,
  JZ_OP_NEG_I32,
  JZ_OP_NEG_F32,
  JZ_OP_NOT,
  JZ_OP_I32_TO_F32,
  JZ_OP_F32_TO_I32,
  JZ_OP_JUMP,
  JZ_OP_JUMP_FALSE,
  JZ_OP_JUMP_TRUE,
  JZ_OP_JUMP_VALUE, /* Jumps by sBx unless R[A] is null */
  JZ_OP_NEXT,       /* R[A+2] = R[A][R[A+1]++], or jumps by sBx at the end */
  JZ_OP_GET_FIELD,
  JZ_OP_SET_FIELD,  /* R[A].fields[B] = R[C], moves */
  JZ_OP_TAKE_FIELD, /* R[A] = R[B].fields[C], moves */
  JZ_OP_GET_ITEM,
  JZ_OP_GET_KEY,    /* R[A] = R[B][R[C]] or null, for dictionaries */
  JZ_OP_NEW_STRUCT, /* R[A] = a struct of type Bx without its fields */
  JZ_OP_NEW_ARRAY,
  JZ_OP_APPEND, /* R[A] = [..R[A], R[B]], moves */
  JZ_OP_EXTEND,
  JZ_OP_NEW_DICT,
  JZ_OP_SET_KEY, /* R[A] = [..R[A], R[B]: R[C]], moves */
  JZ_OP_EXTEND_DICT,
  JZ_OP_CALL,       /* R[A] = functions[Bx](R[A], R[A+1], ...), moves */
  JZ_OP_CALL_VALUE, /* R[A] = R[B](R[A], R[A+1], ...), moves */
  JZ_OP_RETURN,
  JZ_OP_RETURN_VOID,
} jz_opcode;

typedef uint32_t jz_instruction;

#define JZ_MAX_REGISTERS 256
#define JZ_MAX_BX        UINT16_MAX

static inline jz_instruction
jz_encode_abc(jz_opcode op, unsigned a, unsigned b, unsigned c)
{
  return (uint32_t)op | a << 8 | b << 16 | c << 24;
}

static inline jz_instruction
jz_encode_abx(jz_opcode op, unsigned a, unsigned bx)
{
  return (uint32_t)op | a << 8 | bx << 16;
}

static inline jz_opcode
jz_decode_op(jz_instruction instruction)
{
  return (jz_opcode)(instruction & 0xff);
}

static inline unsigned
jz_decode_a(jz_instruction instruction)
{
  return instruction >> 8 & 0xff;
}

static inline unsigned
jz_decode_b(jz_instruction instruction)
{
  return instruction >> 16 & 0xff;
}

static inline unsigned
jz_decode_c(jz_instruction instruction)
{
  return instruction >> 24;
}

static inline unsigned
jz_decode_bx(jz_instruction instruction)
{
  return instruction >> 16;
}

static inline int
jz_decode_sbx(jz_instruction instruction)
{
  return (int16_t)(uint16_t)(instruction >> 16);
}

typedef struct
{
  const char* name;
  const char* file; /* NULL for the script itself */
  const jz_type* type;
  bool external;
  bool owns_objects;
  size_t param_count;
  size_t register_count;
  jz_instruction* code;
  uint32_t* lines;
  size_t code_count;
  jz_value* constants;
  size_t constant_count;
} jz_function;

/* Owns everything it needs to run. Zero-initialize before use */
typedef struct
{
  jz_arena arena;
  jz_type_table types;
  jz_function* functions;
  size_t function_count;
  size_t main;
  const jz_struct_info** structs;
  size_t struct_count;
  const char** global_names;
  size_t global_count;
} jz_program;

void
jz_program_free(jz_program* program);

void
jz_program_print(FILE* stream, const jz_program* program);
