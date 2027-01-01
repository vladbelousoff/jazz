#pragma once

#include "jz_hir.h"

/*
 * Finds the last use of every local on each way through the function, and the
 * fields that a struct update can take out of the old struct. This lets most
 * updates change objects in place. Also chooses for every local struct without
 * objects in it whether it is boxed or in registers. Returns false when it runs
 * out of memory.
 */
bool
jz_analyze_locals(const jz_hir_function* function);

/* Whether this is a struct that comes in registers */
bool
jz_comes_flat(const jz_expr* expr);

/* Whether this is an inline struct that comes from a place where it is boxed */
static inline bool
jz_comes_boxed(const jz_expr* expr)
{
  return jz_type_is_flat(expr->type) && !jz_comes_flat(expr);
}
