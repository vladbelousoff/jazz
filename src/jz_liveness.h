#pragma once

#include "jz_hir.h"

/*
 * Finds the last use of every local on each way through the function, and the
 * fields that a struct update can take out of the old struct. This lets most
 * updates change objects in place. Also finds the inline structs that should
 * stay boxed, because they mostly go from one object to another. Returns false
 * when it runs out of memory.
 */
bool
jz_analyze_locals(const jz_hir_function* function);

/* Whether this is an inline struct that comes from a place where it is boxed */
bool
jz_comes_boxed(const jz_expr* expr);
