#pragma once

#include "jz.h"

/* Compare the ids, which jz_names keeps unique. The text is for messages */
typedef struct
{
  const char* text; /* NULL when there is no name, and the id is zero */
  jz_id id;
} jz_name;
