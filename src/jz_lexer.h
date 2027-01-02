#pragma once

#include <stdbool.h>

#include "jz_token.h"

/* The file is only for the tokens, and can be NULL */
JZ_API bool
jz_tokenize(jz_token_array* out,
            const char* input,
            const char* file,
            jz_syntax_error* error);
