#pragma once

#include "jz.h"

#include <stdbool.h>

/* The functions of fs.jz */

bool
jz_fs_read(jz_vm* vm,
           const jz_value* args,
           size_t arg_count,
           jz_value* result,
           void* user);

bool
jz_fs_write(jz_vm* vm,
            const jz_value* args,
            size_t arg_count,
            jz_value* result,
            void* user);

bool
jz_fs_append(jz_vm* vm,
             const jz_value* args,
             size_t arg_count,
             jz_value* result,
             void* user);

bool
jz_fs_exists(jz_vm* vm,
             const jz_value* args,
             size_t arg_count,
             jz_value* result,
             void* user);

bool
jz_fs_remove(jz_vm* vm,
             const jz_value* args,
             size_t arg_count,
             jz_value* result,
             void* user);

bool
jz_fs_list(jz_vm* vm,
           const jz_value* args,
           size_t arg_count,
           jz_value* result,
           void* user);

bool
jz_fs_create_directory(jz_vm* vm,
                       const jz_value* args,
                       size_t arg_count,
                       jz_value* result,
                       void* user);
