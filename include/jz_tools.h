/* For programs like `jazz`. These print to stdout */
#pragma once

#include "jz.h"

#ifdef __cplusplus
extern "C" {
#endif

/* As JSON, without checking types or loading imports */
bool
jz_print_ast(const char* text);

/* The compiled instructions. The host doesn't need the external functions */
bool
jz_print_bytecode(jz_vm* vm, const char* text);

#ifdef __cplusplus
}
#endif
