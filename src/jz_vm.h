#pragma once

#include "jz.h"
#include "jz_bytecode.h"
#include "jz_module.h"
#include "jz_report.h"

#include <stdbool.h>

struct jz_script
{
  size_t count;
  jz_vm* vm; /* NULL when the machine is gone */
  jz_script* next;
  jz_program program;
  struct jz_external* externals; /* From the libraries of its packages */
};

/* Adds a loaded script to its machine, unless a function is missing */
bool
jz_script_bind(jz_script* script);

void
jz_vm_error(jz_vm* vm, const char* fmt, ...);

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
jz_callback_init(jz_callback* callback, jz_script* script, jz_value callee);

bool
jz_callback_call(jz_callback* callback, jz_value* out);

jz_loader
jz_vm_loader(const jz_vm* vm);

/* NULL when no packages were added */
const jz_directory*
jz_vm_packages(const jz_vm* vm);

jz_reporter*
jz_vm_reporter(jz_vm* vm);

/* What a library calls while its package starts. Otherwise these do nothing */

bool
jz_vm_register_package(jz_vm* vm,
                       const char* name,
                       const char* type,
                       jz_external_fn fn,
                       void* user,
                       void (*release)(void* user));

void
jz_vm_package_error(jz_vm* vm, const char* message);
