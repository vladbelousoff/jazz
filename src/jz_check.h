#pragma once

#include "jz_arena.h"
#include "jz_bytecode.h"
#include "jz_hir.h"
#include "jz_module.h"
#include "jz_names.h"
#include "jz_report.h"

#include <stdbool.h>

/*
 * Reports every mistake it finds. The checked program lives in the arena, while the
 * types, structs and globals it declares go to the program and outlive it. The
 * modules run in order, and the last one is the script. Each of them can use
 * its own package and the packages of the modules that it imports. The names
 * have to contain the ones of the modules, and get those that are made here.
 */
bool
jz_check(jz_arena* arena,
         jz_reporter* reporter,
         const jz_module* modules,
         jz_names* names,
         jz_program* program,
         jz_hir_program* out);
