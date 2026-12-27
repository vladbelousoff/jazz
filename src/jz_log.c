#define _POSIX_C_SOURCE 200809L /* For localtime_r */

#include "jz_log.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>

#include "jz_util.h"

#if JZ_DEBUG
static const char*
jz_timestamp(char* buf, size_t buf_size)
{
  /* The result of localtime is shared by all threads */
  time_t now = time(NULL);
  struct tm tmv;
#if defined(_WIN32)
  bool ok = localtime_s(&tmv, &now) == 0;
#else
  bool ok = localtime_r(&now, &tmv) != NULL;
#endif
  if (!ok || strftime(buf, buf_size, "%H:%M:%S", &tmv) == 0)
    return "";
  return buf;
}
#endif

void
jz_log_printf(jz_log_level level,
#if JZ_DEBUG
              const char* file, unsigned line,
#endif
              const char* fmt, ...)
{
  char buf[1024];
  int off = 0;

#if JZ_DEBUG
  if (level != JZ_LOG_DBG) {
    char time_buf[16];
    off = snprintf(buf, sizeof(buf), "%s|%s %s:%u ",
                   jz_log_level_name(level),
                   jz_timestamp(time_buf, sizeof(time_buf)),
                   jz_path_basename(file), line);
  }

  if (off < 0)
    return;
#endif

  size_t pos = (size_t)off;
  if (pos >= sizeof(buf))
    pos = sizeof(buf) - 1;

  va_list ap;
  va_start(ap, fmt);
  const int msg = vsnprintf(buf + pos, sizeof(buf) - pos, fmt, ap);
  va_end(ap);

  if (msg < 0)
    return;

  pos += (size_t)msg;
  if (pos >= sizeof(buf) - 1)
    pos = sizeof(buf) - 2;

  buf[pos] = '\n';
  buf[pos + 1] = 0;

  FILE* stream = level == JZ_LOG_ERR ? stderr : stdout;
  fputs(buf, stream);
}
