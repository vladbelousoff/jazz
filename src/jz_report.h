#pragma once

#include "jz.h"
#include "jz_token.h"

#include <stdbool.h>

typedef struct
{
  jz_reporter_fn fn; /* NULL for stderr */
  void* user;
  void (*release)(void* user);
  bool is_busy; /* What fails in the reporter itself goes to stderr */
} jz_reporter;

/* Fills in the text. Without a machine the reporter is NULL */
void
jz_report_send(jz_reporter* reporter, jz_report report);

/* For a mistake in a script. The file can be NULL, and the line 0 */
void
jz_report_mistake(jz_reporter* reporter,
                  const char* file,
                  size_t line,
                  size_t column,
                  const char* fmt,
                  ...);

JZ_API void
jz_report_syntax(jz_reporter* reporter,
                 const char* file,
                 const jz_syntax_error* error);

void
jz_report_out_of_memory(jz_reporter* reporter);
