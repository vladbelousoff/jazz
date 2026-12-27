#pragma once

#include "jz_arena.h"
#include "jz_bytecode.h"
#include "jz_hir.h"
#include "jz_parser.h"

#include <stdbool.h>

/*
 * Logs every error it finds. The checked program lives in the arena, while the
 * types, structs and globals it declares go to the program and outlive it.
 */
bool
jz_check(jz_arena* arena,
         const jz_ast_node* root,
         jz_program* program,
         jz_hir_program* out);
