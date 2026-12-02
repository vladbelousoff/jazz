#pragma once

#include <stdbool.h>

#include "jz_token.h"

bool
jz_tokenize(jz_token_list* out, const char* input);
