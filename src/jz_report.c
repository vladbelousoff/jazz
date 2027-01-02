#include "jz_report.h"

#include "jz_utf8.h"

#include <stdarg.h>
#include <stdio.h>

void
jz_report_send(jz_reporter* reporter, jz_report report)
{
  char text[1024];
  const char* file = report.file ? report.file : "";
  if (report.line == 0) {
    jz_utf8_format(text, sizeof(text), "%s: %s",
                   report.kind == JZ_REPORT_LOAD ? "Error" : "Runtime error",
                   report.message);
  } else if (report.kind == JZ_REPORT_LOAD) {
    jz_utf8_format(text, sizeof(text), "Error at %s%s%u:%u: %s", file,
                   report.file ? ":" : "", report.line, report.column,
                   report.message);
  } else {
    jz_utf8_format(text, sizeof(text), "Runtime error at line %u%s%s in `%s`: %s",
                   report.line, report.file ? " of " : "", file,
                   report.function, report.message);
  }
  report.text = text;

  if (reporter && reporter->fn && !reporter->is_busy) {
    reporter->is_busy = true;
    reporter->fn(&report, reporter->user);
    reporter->is_busy = false;
  } else {
    fflush(stdout);
    fprintf(stderr, "%s\n", text);
    for (size_t i = 0; i < report.caller_count; ++i) {
      const jz_caller* caller = &report.callers[i];
      fprintf(stderr, "  called from line %u%s%s in `%s`\n", caller->line,
              caller->file ? " of " : "", caller->file ? caller->file : "",
              caller->function);
    }
    if (report.hidden_caller_count > 0) {
      fprintf(stderr, "  and %zu more\n", report.hidden_caller_count);
    }
  }
}

void
jz_report_mistake(jz_reporter* reporter,
                  const char* file,
                  size_t line,
                  size_t column,
                  const char* fmt,
                  ...)
{
  char message[512];
  va_list ap;
  va_start(ap, fmt);
  jz_utf8_format_args(message, sizeof(message), fmt, ap);
  va_end(ap);

  jz_report_send(reporter, (jz_report){
                             .kind = JZ_REPORT_LOAD,
                             .file = file,
                             .line = (uint32_t)line,
                             .column = (uint32_t)column,
                             .message = message,
                           });
}

void
jz_report_syntax(jz_reporter* reporter,
                 const char* file,
                 const jz_syntax_error* error)
{
  if (error->message[0]) {
    jz_report_mistake(reporter, file, error->line, error->column, "%s",
                      error->message);
  } else {
    jz_report_out_of_memory(reporter);
  }
}

void
jz_report_out_of_memory(jz_reporter* reporter)
{
  jz_report_mistake(reporter, NULL, 0, 0, "Out of memory");
}
