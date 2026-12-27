#include "jz_bytecode.h"
#include "jz_value.h"

typedef enum
{
  JZ_LAYOUT_NONE,
  JZ_LAYOUT_A,
  JZ_LAYOUT_AB,
  JZ_LAYOUT_ABC,
  JZ_LAYOUT_INT,
  JZ_LAYOUT_CONST,
  JZ_LAYOUT_GLOBAL,
  JZ_LAYOUT_JUMP,
  JZ_LAYOUT_TEST,
  JZ_LAYOUT_GET_FIELD,
  JZ_LAYOUT_SET_FIELD,
  JZ_LAYOUT_STRUCT,
  JZ_LAYOUT_FUNCTION,
} jz_layout;

typedef struct
{
  const char* name;
  jz_layout layout;
} jz_opcode_info;

static const jz_opcode_info jz_opcodes[] = {
  [JZ_OP_MOVE] = {"move", JZ_LAYOUT_AB},
  [JZ_OP_COPY] = {"copy", JZ_LAYOUT_AB},
  [JZ_OP_CLEAR] = {"clear", JZ_LAYOUT_A},
  [JZ_OP_LOAD_NULL] = {"load_null", JZ_LAYOUT_A},
  [JZ_OP_LOAD_BOOL] = {"load_bool", JZ_LAYOUT_INT},
  [JZ_OP_LOAD_INT] = {"load_int", JZ_LAYOUT_INT},
  [JZ_OP_LOAD_CONST] = {"load_const", JZ_LAYOUT_CONST},
  [JZ_OP_GET_GLOBAL] = {"get_global", JZ_LAYOUT_GLOBAL},
  [JZ_OP_SET_GLOBAL] = {"set_global", JZ_LAYOUT_GLOBAL},
  [JZ_OP_ADD_I32] = {"add_i32", JZ_LAYOUT_ABC},
  [JZ_OP_SUB_I32] = {"sub_i32", JZ_LAYOUT_ABC},
  [JZ_OP_MUL_I32] = {"mul_i32", JZ_LAYOUT_ABC},
  [JZ_OP_DIV_I32] = {"div_i32", JZ_LAYOUT_ABC},
  [JZ_OP_MOD_I32] = {"mod_i32", JZ_LAYOUT_ABC},
  [JZ_OP_ADD_F32] = {"add_f32", JZ_LAYOUT_ABC},
  [JZ_OP_SUB_F32] = {"sub_f32", JZ_LAYOUT_ABC},
  [JZ_OP_MUL_F32] = {"mul_f32", JZ_LAYOUT_ABC},
  [JZ_OP_DIV_F32] = {"div_f32", JZ_LAYOUT_ABC},
  [JZ_OP_MOD_F32] = {"mod_f32", JZ_LAYOUT_ABC},
  [JZ_OP_ADD_STRING] = {"add_string", JZ_LAYOUT_ABC},
  [JZ_OP_EQ_I32] = {"eq_i32", JZ_LAYOUT_ABC},
  [JZ_OP_LT_I32] = {"lt_i32", JZ_LAYOUT_ABC},
  [JZ_OP_LE_I32] = {"le_i32", JZ_LAYOUT_ABC},
  [JZ_OP_EQ_F32] = {"eq_f32", JZ_LAYOUT_ABC},
  [JZ_OP_LT_F32] = {"lt_f32", JZ_LAYOUT_ABC},
  [JZ_OP_LE_F32] = {"le_f32", JZ_LAYOUT_ABC},
  [JZ_OP_EQ] = {"eq", JZ_LAYOUT_ABC},
  [JZ_OP_NEG_I32] = {"neg_i32", JZ_LAYOUT_AB},
  [JZ_OP_NEG_F32] = {"neg_f32", JZ_LAYOUT_AB},
  [JZ_OP_NOT] = {"not", JZ_LAYOUT_AB},
  [JZ_OP_I32_TO_F32] = {"i32_to_f32", JZ_LAYOUT_AB},
  [JZ_OP_F32_TO_I32] = {"f32_to_i32", JZ_LAYOUT_AB},
  [JZ_OP_JUMP] = {"jump", JZ_LAYOUT_JUMP},
  [JZ_OP_JUMP_FALSE] = {"jump_false", JZ_LAYOUT_TEST},
  [JZ_OP_JUMP_TRUE] = {"jump_true", JZ_LAYOUT_TEST},
  [JZ_OP_JUMP_VALUE] = {"jump_value", JZ_LAYOUT_TEST},
  [JZ_OP_NEXT] = {"next", JZ_LAYOUT_TEST},
  [JZ_OP_GET_FIELD] = {"get_field", JZ_LAYOUT_GET_FIELD},
  [JZ_OP_SET_FIELD] = {"set_field", JZ_LAYOUT_SET_FIELD},
  [JZ_OP_TAKE_FIELD] = {"take_field", JZ_LAYOUT_GET_FIELD},
  [JZ_OP_GET_ITEM] = {"get_item", JZ_LAYOUT_ABC},
  [JZ_OP_GET_KEY] = {"get_key", JZ_LAYOUT_ABC},
  [JZ_OP_NEW_STRUCT] = {"new_struct", JZ_LAYOUT_STRUCT},
  [JZ_OP_NEW_ARRAY] = {"new_array", JZ_LAYOUT_INT},
  [JZ_OP_APPEND] = {"append", JZ_LAYOUT_AB},
  [JZ_OP_EXTEND] = {"extend", JZ_LAYOUT_AB},
  [JZ_OP_NEW_DICT] = {"new_dict", JZ_LAYOUT_A},
  [JZ_OP_SET_KEY] = {"set_key", JZ_LAYOUT_ABC},
  [JZ_OP_EXTEND_DICT] = {"extend_dict", JZ_LAYOUT_AB},
  [JZ_OP_CALL] = {"call", JZ_LAYOUT_FUNCTION},
  [JZ_OP_CALL_VALUE] = {"call_value", JZ_LAYOUT_AB},
  [JZ_OP_RETURN] = {"return", JZ_LAYOUT_A},
  [JZ_OP_RETURN_VOID] = {"return_void", JZ_LAYOUT_NONE},
};

void
jz_program_free(jz_program* program)
{
  for (size_t i = 0; i < program->function_count; ++i) {
    jz_function* function = &program->functions[i];
    for (size_t j = 0; j < function->constant_count; ++j) {
      jz_value_clear(&function->constants[j]);
    }
  }

  jz_arena_free(&program->arena);
  *program = (jz_program){0};
}

static void
jz_instruction_print(FILE* stream,
                     const jz_program* program,
                     const jz_function* function,
                     size_t index)
{
  jz_instruction code = function->code[index];
  const jz_opcode_info* info = &jz_opcodes[jz_decode_op(code)];
  unsigned a = jz_decode_a(code);
  unsigned b = jz_decode_b(code);
  unsigned c = jz_decode_c(code);
  unsigned bx = jz_decode_bx(code);
  int sbx = jz_decode_sbx(code);
  long target = (long)index + 1 + sbx;

  fprintf(stream, "  %4zu  line %-4u ", index, function->lines[index]);
  if (info->layout == JZ_LAYOUT_NONE) {
    fprintf(stream, "%s\n", info->name);
    return;
  }

  fprintf(stream, "%-12s ", info->name);
  switch (info->layout) {
    case JZ_LAYOUT_NONE:
      break;
    case JZ_LAYOUT_A:
      fprintf(stream, "r%u", a);
      break;
    case JZ_LAYOUT_AB:
      fprintf(stream, "r%u r%u", a, b);
      break;
    case JZ_LAYOUT_ABC:
      fprintf(stream, "r%u r%u r%u", a, b, c);
      break;
    case JZ_LAYOUT_INT:
      fprintf(stream, "r%u %d", a, sbx);
      break;
    case JZ_LAYOUT_CONST: {
      jz_value constant = function->constants[bx];
      const char* quote = constant.tag == JZ_TAG_STRING ? "\"" : "";
      fprintf(stream, "r%u %s", a, quote);
      jz_value_print(stream, constant);
      fputs(quote, stream);
      break;
    }
    case JZ_LAYOUT_GLOBAL:
      fprintf(stream, "r%u %s", a, program->global_names[bx]);
      break;
    case JZ_LAYOUT_JUMP:
      fprintf(stream, "-> %ld", target);
      break;
    case JZ_LAYOUT_TEST:
      fprintf(stream, "r%u -> %ld", a, target);
      break;
    case JZ_LAYOUT_GET_FIELD:
      fprintf(stream, "r%u r%u .%u", a, b, c);
      break;
    case JZ_LAYOUT_SET_FIELD:
      fprintf(stream, "r%u .%u r%u", a, b, c);
      break;
    case JZ_LAYOUT_STRUCT:
      fprintf(stream, "r%u %s", a, program->structs[bx]->name);
      break;
    case JZ_LAYOUT_FUNCTION:
      fprintf(stream, "r%u %s", a, program->functions[bx].name);
      break;
  }
  fputc('\n', stream);
}

void
jz_program_print(FILE* stream, const jz_program* program)
{
  const char* separator = "";
  for (size_t i = 0; i < program->function_count; ++i) {
    const jz_function* function = &program->functions[i];
    if (function->external) {
      continue;
    }

    fprintf(stream, "%s%s: %zu params, %zu registers\n", separator,
            function->name, function->param_count, function->register_count);
    for (size_t j = 0; j < function->code_count; ++j) {
      jz_instruction_print(stream, program, function, j);
    }
    separator = "\n";
  }
}
