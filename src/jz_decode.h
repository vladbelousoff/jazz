#pragma once

#include "jz.h"

#include <stdbool.h>
#include <stddef.h>

/* `json.decode`. Expects what `json.encode` makes of the same type */
bool
jz_json_decode(jz_script* script,
               const jz_value* args,
               size_t arg_count,
               jz_value* result,
               void* user);
