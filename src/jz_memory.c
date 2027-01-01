#include "jz_memory.h"

#include <stdint.h>
#include <stdlib.h>

void*
jz_grow(void* items, size_t* capacity, size_t needed, size_t size)
{
  if (needed <= *capacity) {
    return items;
  }

  size_t count = *capacity ? *capacity * 2 : 4;
  count = count < needed ? needed : count;
  if (count > SIZE_MAX / size) {
    return NULL;
  }

  items = realloc(items, count * size);
  *capacity = items ? count : *capacity;
  return items;
}
