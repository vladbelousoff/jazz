#pragma once

#include "jz.h"

/* As JSON, without checking types or loading imports */
bool
jazz_print_ast(const char* text);

/* The compiled instructions. They don't need the external functions */
bool
jazz_print_bytecode(jz_vm* vm, const char* text);
