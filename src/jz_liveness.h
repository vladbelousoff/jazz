#pragma once

#include "jz_hir.h"

/*
 * Finds the last use of every local on each way through the function, and the
 * fields that a struct update can take out of the old struct. This lets most
 * updates change objects in place. Returns false when it runs out of memory.
 */
bool
jz_mark_last_uses(const jz_hir_function* function);
