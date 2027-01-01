#pragma once

#include "jz.h"

#include <stdbool.h>

/* The functions of syntax.jz */

bool
jz_syntax_tokenize(jz_script* script,
                   const jz_value* args,
                   size_t arg_count,
                   jz_value* result,
                   void* user);

bool
jz_syntax_tokenize_file(jz_script* script,
                        const jz_value* args,
                        size_t arg_count,
                        jz_value* result,
                        void* user);

bool
jz_syntax_parse(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user);

bool
jz_syntax_parse_file(jz_script* script,
                     const jz_value* args,
                     size_t arg_count,
                     jz_value* result,
                     void* user);
