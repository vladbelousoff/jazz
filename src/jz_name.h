#pragma once

#include "jz.h"

/* Compare the ids, the text is only for messages */
typedef struct
{
  const char* text; /* NULL when there is no name, and the id is zero */
  jz_id id;
} jz_name;

static inline jz_name
jz_name_of(const char* text)
{
  return (jz_name){text, jz_id_of(text)};
}
