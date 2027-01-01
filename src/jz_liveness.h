#pragma once

#include "jz_hir.h"

/*
 * Finds the last use of every local on each way through the function, and the
 * fields that a struct update can take out of the old struct. This lets most
 * updates change objects in place. Also chooses for every local struct without
 * objects in it whether it is boxed or in registers, and puts small arrays into
 * registers if nothing needs the object. Returns false when it runs out of
 * memory.
 */
bool
jz_analyze_locals(const jz_hir_function* function);

/* Whether this is a struct that comes in registers */
bool
jz_comes_flat(const jz_expr* expr);

/*
 * Whether the items of a new array can be in registers. Its type doesn't tell
 * the length, so this only works where the array itself is in sight.
 */
bool
jz_array_can_spread(const jz_expr* expr);

/*
 * The variable if this is a local array. To read an item or the length of one,
 * or to loop over it, doesn't need an object.
 */
static inline jz_variable*
jz_local_array(const jz_expr* expr)
{
  return expr->kind == JZ_EXPR_LOCAL && expr->type->kind == JZ_TYPE_ARRAY
         ? expr->variable
         : NULL;
}

/* The same, but only if it is in registers */
static inline const jz_variable*
jz_flat_array(const jz_expr* expr)
{
  const jz_variable* array = jz_local_array(expr);
  return array && jz_variable_is_flat(array) ? array : NULL;
}

/* Whether this is a call of `length` for an array */
bool
jz_is_array_length(const jz_expr* expr);

/* The name of a builtin starts with a dot, like `.range` */
bool
jz_is_builtin_call(const jz_expr* expr, const char* host_name);

/* Whether this is an inline struct that comes from a place where it is boxed */
static inline bool
jz_comes_boxed(const jz_expr* expr)
{
  return jz_type_is_flat(expr->type) && !jz_comes_flat(expr);
}
