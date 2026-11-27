#pragma once

#include "jz_token.h"

int
jz_tokenize(jz_token_list* out, const char* input);

void
jz_token_list_free(jz_token_list* list);
