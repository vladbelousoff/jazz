#pragma once

#include <stddef.h>
#include <time.h>

typedef enum
{
  JZ_LOG_DBG,
  JZ_LOG_INF,
  JZ_LOG_WRN,
  JZ_LOG_ERR,
} jz_log_level;

static inline const char*
jz_timestamp(char* buf, size_t buf_size)
{
  time_t now = time(NULL);
  struct tm* tmv = localtime(&now);
  if (!tmv || strftime(buf, buf_size, "%H:%M:%S", tmv) == 0)
    return "";
  return buf;
}

static inline const char*
jz_log_level_name(jz_log_level level)
{
  static const char* names[] = {
    [JZ_LOG_DBG] = "DBG",
    [JZ_LOG_INF] = "INF",
    [JZ_LOG_WRN] = "WRN",
    [JZ_LOG_ERR] = "ERR",
  };

  return names[level];
}

void
jz_log_printf(jz_log_level level,
#if JZ_DEBUG
              const char* file, unsigned line,
#endif
              const char* fmt, ...);

#if JZ_DEBUG
#define jz_log(level, ...)                                   \
  do {                                                       \
    jz_log_printf((level), __FILE__, __LINE__, __VA_ARGS__); \
  } while (0)
#else
#define jz_log(level, ...)                              \
  do {                                                  \
    if ((level) == JZ_LOG_ERR || (level) == JZ_LOG_INF) \
      jz_log_printf((level), __VA_ARGS__);              \
  } while (0)
#endif

#define jz_log_if(cond, level, ...) \
  do {                              \
    if (cond)                       \
      jz_log((level), __VA_ARGS__); \
  } while (0)
