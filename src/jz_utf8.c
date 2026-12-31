#include "jz_utf8.h"

#include "jz_util.h"

#include <stdio.h>

typedef struct
{
  uint32_t first;
  uint32_t last;
} jz_utf8_range;

/*
 * Whole blocks of letters, so the tables stay short and don't depend on the
 * version of Unicode. They leave out spaces, invisible characters, common
 * punctuation, symbols and emoji.
 */
static const jz_utf8_range jz_utf8_letters[] = {
  {0x00AA, 0x00AA},
  {0x00B5, 0x00B5},
  {0x00BA, 0x00BA},
  {0x00C0, 0x00D6},
  {0x00D8, 0x00F6},
  {0x00F8, 0x02FF},
  {0x0370, 0x037D},
  {0x037F, 0x05FF},
  {0x0610, 0x061A},
  {0x0620, 0x0669},
  {0x066E, 0x167F},
  {0x1681, 0x180A},
  {0x180F, 0x1FFF},
  {0x2071, 0x2071},
  {0x207F, 0x207F},
  {0x2090, 0x209C},
  {0x2102, 0x218F},
  {0x2C00, 0x2DFF},
  {0x3005, 0x3007},
  {0x3021, 0x302F},
  {0x3031, 0xD7FF},
  {0xF900, 0xFD3D},
  {0xFD50, 0xFDFB},
  {0xFE70, 0xFEFC},
  {0xFF21, 0xFF3A},
  {0xFF41, 0xFF5A},
  {0xFF66, 0xFFDC},
  {0x10000, 0x1EFFF},
  {0x20000, 0x3FFFF},
};

static const jz_utf8_range jz_utf8_marks[] = {
  {0x0300, 0x036F},
  {0x20D0, 0x20FF},
  {0xFE20, 0xFE2F},
  {0xFF10, 0xFF19},
};

static bool
jz_utf8_in(const jz_utf8_range* ranges, size_t count, uint32_t c)
{
  for (size_t i = 0; i < count && c >= ranges[i].first; ++i) {
    if (c <= ranges[i].last) {
      return true;
    }
  }

  return false;
}

bool
jz_utf8_is_letter(uint32_t c)
{
  return jz_utf8_in(jz_utf8_letters, jz_countof(jz_utf8_letters), c);
}

bool
jz_utf8_is_mark(uint32_t c)
{
  return jz_utf8_in(jz_utf8_marks, jz_countof(jz_utf8_marks), c);
}

/* Returns 0 when no character can start with this byte */
static size_t
jz_utf8_size(char first)
{
  unsigned char c = (unsigned char)first;
  return c < 0x80 ? 1
       : c < 0xC2 ? 0
       : c < 0xE0 ? 2
       : c < 0xF0 ? 3
       : c < 0xF5 ? 4
                  : 0;
}

size_t
jz_utf8_decode(const char* text, uint32_t* out)
{
  size_t size = *text ? jz_utf8_size(*text) : 0;
  if (size <= 1) {
    *out = (unsigned char)*text;
    return size;
  }

  uint32_t c = (unsigned char)*text & (0x7Fu >> size);
  for (size_t i = 1; i < size; ++i) {
    /* This also stops at the end of the text */
    if (!jz_utf8_is_continuation(text[i])) {
      return 0;
    }
    c = (c << 6) | ((unsigned char)text[i] & 0x3Fu);
  }

  /* Characters must use the shortest form, and surrogates aren't any */
  if ((size == 3 && c < 0x800) || (size == 4 && c < 0x10000)
      || (c >= 0xD800 && c <= 0xDFFF) || c > 0x10FFFF) {
    return 0;
  }

  *out = c;
  return size;
}

bool
jz_utf8_is_text(const char* text, size_t length)
{
  size_t i = 0;
  uint32_t c;
  for (size_t size; i < length; i += size) {
    size = jz_utf8_decode(text + i, &c);
    if (!size) {
      return false;
    }
  }

  return true;
}

size_t
jz_utf8_encode(uint32_t c, char* out)
{
  if ((c >= 0xD800 && c <= 0xDFFF) || c > 0x10FFFF) {
    return 0;
  }
  if (c < 0x80) {
    out[0] = (char)c;
    return 1;
  }

  size_t size = c < 0x800   ? 2
              : c < 0x10000 ? 3
                            : 4;
  for (size_t i = size - 1; i > 0; --i) {
    out[i] = (char)(0x80 | (c & 0x3F));
    c >>= 6;
  }
  out[0] = (char)((0xF00u >> size) | c);
  return size;
}

size_t
jz_utf8_format_args(char* buffer, size_t size, const char* fmt, va_list ap)
{
  if (size == 0) {
    return 0;
  }

  int needed = vsnprintf(buffer, size, fmt, ap);
  if (needed < 0) {
    buffer[0] = 0;
    return 0;
  }

  size_t length = (size_t)needed;
  if (length < size) {
    return length;
  }

  /* The text was cut, so drop the last character if it is incomplete */
  length = size - 1;
  size_t start = length;
  while (start > 0 && length - start < 3
         && jz_utf8_is_continuation(buffer[start - 1])) {
    --start;
  }
  if (start > 0 && jz_utf8_size(buffer[start - 1]) > length - start + 1) {
    length = start - 1;
  }

  buffer[length] = 0;
  return length;
}

size_t
jz_utf8_format(char* buffer, size_t size, const char* fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  size_t length = jz_utf8_format_args(buffer, size, fmt, ap);
  va_end(ap);
  return length;
}
