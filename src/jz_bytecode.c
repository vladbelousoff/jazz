#include "jz_bytecode.h"
#include "jz_value.h"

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
