#pragma once

#include <stdbool.h>

#include "jz_token.h"

bool
jz_tokenize(jz_token_array* out, const char* input, const char* file);
