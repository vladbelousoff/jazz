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

/*
 * Checks and compiles a text, without looking for the functions of the host.
 * Imports start in the directory. The file is only for reports, and can be NULL.
 * So can `disk`, which is the path that a debugger shows instead.
 */
JZ_API bool
jz_program_load(jz_program* program,
                jz_vm* vm,
                const char* directory,
                const char* file,
                const char* disk,
                const char* input);

/* Adds a loaded script to its machine, unless a function is missing */
bool
jz_script_bind(jz_script* script);

void
jz_vm_error(jz_vm* vm, const char* fmt, ...);

typedef struct
{
  const jz_function* function; /* NULL for an extra one, see LEAVE_BLOCK */
  const jz_instruction* pc;    /* After the instruction that runs */
  jz_value* base;
  bool boxes_result; /* The caller can't take an inline struct in registers */
} jz_frame;

/* Where the function is, or where it is declared if the host has it */
uint32_t
jz_frame_line(const jz_frame* frame);

/* For the running `external` function. NULL if it has no such type */
const jz_type*
jz_script_arg_type(const jz_script* script, size_t index);

/* All scripts of the machine, linked by `next` */
jz_script*
jz_vm_scripts(const jz_vm* vm);

/* Of the script that runs outside of functions, or NULL */
const jz_value*
jz_vm_globals(const jz_vm* vm);

/* NULL unless the host wants to debug */
struct jz_debugger*
jz_vm_debugger(const jz_vm* vm);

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
