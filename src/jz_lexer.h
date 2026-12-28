#pragma once

#include <stdbool.h>

#include "jz_token.h"

/* Logs what is wrong, unless there is an error to fill in */
bool
jz_tokenize(jz_token_array* out,
            const char* input,
            const char* file,
            jz_syntax_error* error);
