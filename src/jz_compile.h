#pragma once

#include "jz_bytecode.h"
#include "jz_hir.h"
#include "jz_report.h"

#include <stdbool.h>

/*
 * For a debugger, the code says where statements start and which variables there
 * are, and keeps their values until the end of the block.
 */
bool
jz_compile(const jz_hir_program* source,
           jz_reporter* reporter,
           bool debugs,
           jz_program* program);
