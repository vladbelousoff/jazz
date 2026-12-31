#include "jz_bytecode.h"
#include "jz_value.h"
#include "jz_value_json.h"

#include <ctype.h>

typedef enum
{
  JZ_LAYOUT_NONE,
  JZ_LAYOUT_A,
  JZ_LAYOUT_AB,
  JZ_LAYOUT_ABC,
  JZ_LAYOUT_ABS,
  JZ_LAYOUT_ABK,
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
#define X(name, layout) [JZ_OP_##name] = {#name, JZ_LAYOUT_##layout},
  JZ_OPCODES(X)
#undef X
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
jz_opcode_print(FILE* stream, const char* name)
{
  char text[20] = {0};
  for (size_t i = 0; name[i] && i < sizeof(text) - 1; ++i) {
    text[i] = (char)tolower((unsigned char)name[i]);
  }
  fprintf(stream, "%-15s ", text);
}

/* Strings get quotes, and stay on one line */
static void
jz_constant_print(FILE* stream, jz_value constant)
{
  jz_value text;
  if (constant.tag != JZ_TAG_STRING) {
    jz_value_print(stream, constant, "");
  } else if (jz_value_json_string(constant, JZ_JSON_COMPACT, &text)) {
    jz_value_print(stream, text, "");
    jz_value_clear(&text);
  }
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
  jz_opcode_print(stream, info->name);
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
    case JZ_LAYOUT_ABS:
      fprintf(stream, "r%u r%u %d", a, b, jz_decode_sc(code));
      break;
    case JZ_LAYOUT_ABK:
      fprintf(stream, "r%u r%u ", a, b);
      jz_constant_print(stream, function->constants[c]);
      break;
    case JZ_LAYOUT_INT:
      fprintf(stream, "r%u %d", a, sbx);
      break;
    case JZ_LAYOUT_CONST:
      fprintf(stream, "r%u ", a);
      jz_constant_print(stream, function->constants[bx]);
      break;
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
      fprintf(stream, "r%u %s", a, program->structs[bx]->name.text);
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

    fprintf(stream, "%s%s: %zu params, ", separator, function->name,
            function->param_count);
    if (function->capture_count > 0) {
      fprintf(stream, "%zu captures, ", function->capture_count);
    }
    fprintf(stream, "%zu registers\n", function->register_count);
    for (size_t j = 0; j < function->code_count; ++j) {
      jz_instruction_print(stream, program, function, j);
    }
    separator = "\n";
  }
}
