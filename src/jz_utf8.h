#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Reads the first character of a null-terminated text. Returns its size in
 * bytes, or 0 when the text is empty or doesn't start with valid UTF-8.
 */
size_t
jz_utf8_decode(const char* text, uint32_t* out);

/*
 * Whether all of a null-terminated text is valid UTF-8. The length leaves out
 * the zero at the end, and the text can't have others.
 */
bool
jz_utf8_is_text(const char* text, size_t length);

/* Writes up to 4 bytes. Returns the size, or 0 when it isn't a character */
size_t
jz_utf8_encode(uint32_t c, char* out);

/* Whether the byte belongs to a character that started before it */
static inline bool
jz_utf8_is_continuation(char c)
{
  return ((unsigned char)c & 0xC0) == 0x80;
}

/* Whether a name can start with the character, which must not be ASCII */
bool
jz_utf8_is_letter(uint32_t c);

/* Accents and digits, which can only follow a letter */
bool
jz_utf8_is_mark(uint32_t c);

/* Like snprintf, but never cuts a character in half. Returns the new length */
size_t
jz_utf8_format(char* buffer, size_t size, const char* fmt, ...);

size_t
jz_utf8_format_args(char* buffer, size_t size, const char* fmt, va_list ap);
