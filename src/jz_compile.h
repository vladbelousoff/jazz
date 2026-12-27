#pragma once

#include "jz_bytecode.h"
#include "jz_hir.h"

#include <stdbool.h>

bool
jz_compile(const jz_hir_program* source, jz_program* program);
