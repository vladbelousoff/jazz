#include "jz_names.h"

#include "jz_memory.h"

#include <string.h>

/* Returns the slot with this id, or the empty one where it belongs */
static jz_known_name*
jz_names_find(const jz_names* names, jz_id id)
{
  size_t i = (size_t)id & (names->capacity - 1);
  while (names->slots[i].id && names->slots[i].id != id) {
    i = (i + 1) & (names->capacity - 1);
  }

  return &names->slots[i];
}

static bool
jz_names_grow(jz_names* names)
{
  jz_names grown = {
    .count = names->count,
    .capacity = names->capacity ? names->capacity * 2 : 256,
  };
  grown.slots = jz_calloc(grown.capacity, sizeof(*grown.slots));
  if (!grown.slots) {
    return false;
  }

  for (size_t i = 0; i < names->capacity; ++i) {
    if (names->slots[i].id) {
      *jz_names_find(&grown, names->slots[i].id) = names->slots[i];
    }
  }

  jz_free(names->slots);
  *names = grown;
  return true;
}

bool
jz_names_add(jz_names* names,
             const char* text,
             size_t length,
             jz_id id,
             const jz_known_name** other)
{
  /* Zero stands for no name, so a real one can't have it */
  static const jz_known_name no_name = {.text = ""};
  *other = NULL;
  if (!id) {
    *other = &no_name;
    return true;
  }

  /* At least half of the slots stay empty */
  if (names->count >= names->capacity / 2 && !jz_names_grow(names)) {
    return false;
  }

  jz_known_name* slot = jz_names_find(names, id);
  if (!slot->id) {
    *slot = (jz_known_name){text, length, id};
    ++names->count;
  } else if (slot->length != length
             || memcmp(slot->text, text, length) != 0) {
    *other = slot;
  }
  return true;
}

void
jz_names_free(jz_names* names)
{
  jz_free(names->slots);
  *names = (jz_names){0};
}
