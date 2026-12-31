#pragma once

#include "jz.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct
{
  const char* text; /* Not copied, and can go on after the name */
  size_t length;
  jz_id id; /* Zero in an empty slot */
} jz_known_name;

/*
 * The names of a script. Everything else only compares ids, so each name has to
 * get in here before, to make sure that no other one has the same id.
 * Zero-initialize before use.
 */
typedef struct
{
  jz_known_name* slots;
  size_t count;
  size_t capacity; /* Zero or a power of two */
} jz_names;

/* For a message with both names */
#define JZ_NAMES_CLASH                                          \
  "The names `%.*s` and `%.*s` have the same id, so rename one"

/*
 * Returns false when it runs out of memory. Sets `other` to the different name
 * with the same id, or to NULL when there is none.
 */
bool
jz_names_add(jz_names* names,
             const char* text,
             size_t length,
             jz_id id,
             const jz_known_name** other);

void
jz_names_free(jz_names* names);
