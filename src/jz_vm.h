#pragma once

#include "jz.h"
#include "jz_bytecode.h"
#include "jz_module.h"

#include <stdbool.h>

bool
jz_vm_run(jz_vm* vm, const jz_program* program);

/*
 * For an external function that is running and calls a function of the script,
 * maybe many times. Put the arguments into `args` before every call, which
 * takes them over, also when it fails. After a failure, the caller has to fail
 * too.
 */
typedef struct
{
  jz_vm* vm;
  jz_value callee;
  const jz_function* function;
  jz_value* args;
} jz_callback;

bool
jz_callback_init(jz_callback* callback, jz_vm* vm, jz_value callee);

bool
jz_callback_call(jz_callback* callback, jz_value* out);

const jz_program*
jz_vm_program(const jz_vm* vm);

jz_loader
jz_vm_loader(const jz_vm* vm);
