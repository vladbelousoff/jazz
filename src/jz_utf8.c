#include "jz_utf8.h"

#include <stdio.h>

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
