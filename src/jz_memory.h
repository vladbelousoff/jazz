#pragma once

#include <stddef.h>

/*
 * Makes room for at least `needed` items, twice as many as before if it has to
 * move them. Returns NULL without enough memory, and changes nothing then.
 */
void*
jz_grow(void* items, size_t* capacity, size_t needed, size_t size);
