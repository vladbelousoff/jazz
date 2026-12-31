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
 * Bx joins B and C. sBx and sC are the same as Bx and C, but signed. R is a
 * register, K a constant and G a global. Jumps are relative to the next
 * instruction.
 *
 * A register that is not in use never holds an object. That is why most
 * instructions can overwrite A without looking at it. A borrowed object isn't
 * counted, and has a tag that keeps it from being released. Only instructions
 * that know the type without the tag can read it.
 *
 * Every opcode comes with the layout that prints it.
 */
#define JZ_OPCODES(X)                                                          \
  X(MOVE, AB) /* R[A] = R[B], leaves null in R[B] */                           \
  X(COPY, AB)                                                                  \
  X(CLEAR, A)                                                                  \
  X(LOAD_NULL, A)                                                              \
  X(LOAD_BOOL, INT)                                                            \
  X(LOAD_INT, INT)                                                             \
  X(LOAD_CONST, CONST)                                                         \
  X(BORROW_CONST, CONST)                                                       \
  X(GET_GLOBAL, GLOBAL)                                                        \
  X(BORROW_GLOBAL, GLOBAL)                                                     \
  X(SET_GLOBAL, GLOBAL)    /* G[Bx] = R[A], moves */                           \
  X(ASSIGN_GLOBAL, GLOBAL) /* The same, but releases the old value */          \
  X(TAKE_GLOBAL, GLOBAL)   /* R[A] = G[Bx], leaves null in G[Bx] */            \
  X(ADD_I32, ABC)                                                              \
  X(SUB_I32, ABC)                                                              \
  X(MUL_I32, ABC)                                                              \
  X(DIV_I32, ABC)                                                              \
  X(MOD_I32, ABC)                                                              \
  X(ADD_INT, ABS) /* R[A] = R[B] + sC */                                       \
  X(MUL_INT, ABS)                                                              \
  X(DIV_INT, ABS) /* Only for a positive sC */                                 \
  X(MOD_INT, ABS)                                                              \
  X(ADD_F32, ABC)                                                              \
  X(SUB_F32, ABC)                                                              \
  X(MUL_F32, ABC)                                                              \
  X(DIV_F32, ABC)                                                              \
  X(MOD_F32, ABC)                                                              \
  X(ADD_CONST, ABK) /* R[A] = R[B] + K[C], for floats */                       \
  X(MUL_CONST, ABK)                                                            \
  X(ADD_STRING, ABC)                                                           \
  X(APPEND_STRING, AB) /* R[A] = R[A] + R[B], in place if possible */          \
  X(EQ_I32, ABC)                                                               \
  X(LT_I32, ABC)                                                               \
  X(LE_I32, ABC)                                                               \
  X(EQ_F32, ABC)                                                               \
  X(LT_F32, ABC)                                                               \
  X(LE_F32, ABC)                                                               \
  X(EQ_STRING, ABC)                                                            \
  X(EQ_SAME, ABC) /* For enums */                                              \
  X(EQ, ABC)                                                                   \
  X(NEG_I32, AB)                                                               \
  X(NEG_F32, AB)                                                               \
  X(NOT, AB)                                                                   \
  X(I32_TO_F32, AB)                                                            \
  X(F32_TO_I32, AB)                                                            \
  X(JUMP, JUMP)                                                                \
  X(JUMP_FALSE, TEST)                                                          \
  X(JUMP_TRUE, TEST)                                                           \
  X(JUMP_VALUE, TEST) /* Jumps by sBx unless R[A] is null */                   \
  X(TEST_EQ_I32, ABC) /* Skips the next jump unless (R[B] == R[C]) == A */     \
  X(TEST_LT_I32, ABC)                                                          \
  X(TEST_LE_I32, ABC)                                                          \
  X(TEST_EQ_INT, ABS) /* The same with sC instead of R[C] */                   \
  X(TEST_LT_INT, ABS)                                                          \
  X(TEST_LE_INT, ABS)                                                          \
  X(TEST_EQ_F32, ABC)                                                          \
  X(TEST_LT_F32, ABC)                                                          \
  X(TEST_LE_F32, ABC)                                                          \
  X(NEXT, TEST)  /* R[A+2] = R[A][R[A+1]++], or jumps by sBx at the end */     \
  X(LOOP, TEST)  /* The same, but jumps by sBx unless at the end */            \
  X(SWITCH, INT) /* Continues at the jump for the member of R[A], and at */    \
                 /* the one after all Bx members when R[A] is null */          \
  X(GET_FIELD, GET_FIELD)                                                      \
  X(BORROW_FIELD, GET_FIELD)                                                   \
  X(SET_FIELD, SET_FIELD)  /* R[A].fields[B] = R[C], moves */                  \
  X(TAKE_FIELD, GET_FIELD) /* R[A] = R[B].fields[C], moves */                  \
  X(GET_ITEM, ABC)                                                             \
  X(BORROW_ITEM, ABC)                                                          \
  X(GET_CHAR, ABC) /* For strings */                                           \
  X(GET_KEY, ABC) /* R[A] = R[B][R[C]] or null, for dictionaries */            \
  X(GET_CONST_KEY, ABK)                                                        \
  X(NEW_STRUCT, STRUCT)  /* R[A] = a struct of type Bx without its fields */   \
  X(MAKE_STRUCT, STRUCT) /* R[A] = Bx { R[A+1], R[A+2], ... }, moves */        \
  X(MAKE_VARIANT, CONST) /* R[A] = K[Bx](R[A+1], R[A+2], ...), moves */        \
  X(UNPACK, A)           /* R[A+1], R[A+2], ... = the values of R[A], moves */ \
  X(NEW_ARRAY, INT)                                                            \
  X(APPEND, AB) /* R[A] = [..R[A], R[B]], moves */                             \
  X(EXTEND, AB)                                                                \
  X(NEW_DICT, A)                                                               \
  X(SET_KEY, ABC) /* R[A] = [..R[A], R[B]: R[C]], moves */                     \
  X(EXTEND_DICT, AB)                                                           \
  X(CLOSURE, FUNCTION) /* R[A] = Bx with R[A+1], R[A+2], ... captured */       \
  X(CALL, FUNCTION)    /* R[A] = functions[Bx](R[A], R[A+1], ...), moves */    \
  X(CALL_EXTERNAL, FUNCTION)                                                   \
  X(CALL_VALUE, AB)      /* R[A] = R[B](R[A], R[A+1], ...), moves */           \
  X(TAIL_CALL, FUNCTION) /* The same, but the result is returned */            \
  X(TAIL_CALL_VALUE, AB) /* Moves R[B], externals continue after it */         \
  X(RETURN, A)           /* Moves. Nothing else in the frame owns an object */ \
  X(RETURN_VOID, NONE)

/* clang-format off */
typedef enum
{
#define X(name, layout) JZ_OP_##name,
  JZ_OPCODES(X)
#undef X
} jz_opcode;
/* clang-format on */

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

static inline int
jz_decode_sc(jz_instruction instruction)
{
  return (int8_t)(uint8_t)(instruction >> 24);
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

typedef struct jz_function
{
  const char* name;
  jz_name host_name;        /* Without the types, only for external functions */
  const jz_name* type_args; /* The same */
  size_t type_arg_count;
  const char* file; /* NULL for the script itself */
  const jz_type* type;
  bool external;
  size_t param_count;   /* The same as in the type, but closer for calls */
  size_t capture_count; /* They follow the parameters in the registers */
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
  const jz_enum_info** enums;
  size_t enum_count;
  const char** global_names;
  size_t global_count;
} jz_program;

void
jz_program_free(jz_program* program);

void
jz_program_print(FILE* stream, const jz_program* program);
