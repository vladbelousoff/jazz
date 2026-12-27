#pragma once

#include "jz.h"
#include "jz_bytecode.h"

#include <stdbool.h>

bool
jz_vm_run(jz_vm* vm, const jz_program* program);

const jz_program*
jz_vm_program(const jz_vm* vm);
