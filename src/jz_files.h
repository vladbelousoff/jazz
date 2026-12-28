#pragma once

#include "jz.h"

#include <stdbool.h>

/* The functions of files.jz */

bool
jz_files_read(jz_vm* vm,
              const jz_value* args,
              size_t arg_count,
              jz_value* result,
              void* user);

bool
jz_files_write(jz_vm* vm,
               const jz_value* args,
               size_t arg_count,
               jz_value* result,
               void* user);

bool
jz_files_append(jz_vm* vm,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user);

bool
jz_files_exists(jz_vm* vm,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user);

bool
jz_files_remove(jz_vm* vm,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user);

bool
jz_files_list(jz_vm* vm,
              const jz_value* args,
              size_t arg_count,
              jz_value* result,
              void* user);

bool
jz_files_create_directory(jz_vm* vm,
                          const jz_value* args,
                          size_t arg_count,
                          jz_value* result,
                          void* user);
