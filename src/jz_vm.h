#pragma once

#include "jz.h"
#include "jz_bytecode.h"
#include "jz_module.h"

#include <stdbool.h>

bool
jz_vm_run(jz_vm* vm, const jz_program* program);

/*
 * Calls a function of the script from an external function that is running.
 * Takes over the arguments, also when it fails. After a failure, the caller has
 * to fail too.
 */
bool
jz_vm_call(jz_vm* vm,
           jz_value callee,
           jz_value* args,
           size_t arg_count,
           jz_value* out);

const jz_program*
jz_vm_program(const jz_vm* vm);

jz_loader
jz_vm_loader(const jz_vm* vm);
