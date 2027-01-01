#pragma once

#include "jz.h"
#include "jz_vm.h"

#include <stdbool.h>

/*
 * A server for the Debug Adapter Protocol, which most editors speak. It has no
 * thread of its own: it looks for messages while a script runs, and only waits
 * for them while the script stands still.
 */
typedef struct jz_debugger jz_debugger;

/* Returns NULL after reporting why nobody can connect */
jz_debugger*
jz_debugger_new(jz_vm* vm, const char* address, uint16_t* port);

/* Tells the editor that the script is done. NULL is fine */
void
jz_debugger_free(jz_debugger* debugger);

bool
jz_debugger_wait(jz_debugger* debugger);

/* Makes it look for messages soon, because something may have taken long */
void
jz_debugger_hurry(jz_debugger* debugger);

/* Before every statement. Returns false if the script has to stop */
bool
jz_debugger_visit(jz_debugger* debugger,
                  const jz_frame* frames,
                  size_t frame_count,
                  bool has_breakpoint);

/* After an error, while the frames are still there */
void
jz_debugger_fail(jz_debugger* debugger,
                 const jz_frame* frames,
                 size_t frame_count,
                 const char* message);

/* A new script can have files with breakpoints */
void
jz_debugger_add_script(jz_debugger* debugger);

void
jz_debugger_print(jz_debugger* debugger,
                  bool is_error,
                  jz_value value,
                  const char* end);
