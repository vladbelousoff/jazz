#pragma once

#include "jz.h"

#include <stdbool.h>

/* The functions of process.jz */

bool
jz_process_run(jz_script* script,
               const jz_value* args,
               size_t arg_count,
               jz_value* result,
               void* user);

bool
jz_process_environment(jz_script* script,
                       const jz_value* args,
                       size_t arg_count,
                       jz_value* result,
                       void* user);

bool
jz_process_fail(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user);
