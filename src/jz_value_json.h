#pragma once

#include <stdbool.h>

#include "jz_value.h"

typedef enum
{
  JZ_JSON_COMPACT,
  JZ_JSON_TWO_SPACES,
  JZ_JSON_FOUR_SPACES,
} jz_json_style;

/*
 * JSON has no enums, functions or handles, so these become strings, and
 * numbers that aren't finite become null.
 */
JZ_API bool
jz_value_json_string(jz_value value, jz_json_style style, jz_value* out);
