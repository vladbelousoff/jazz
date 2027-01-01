#include "jz_lexer.h"

#include "jz_memory.h"
#include "jz_token.h"
#include "jz_utf8.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JZ_UTF8_BOM "\xEF\xBB\xBF"

typedef struct
{
  const char* input;
  const char* file;
  jz_syntax_error* error;
  size_t offset;
  size_t line;
  size_t column;
} jz_lexer;

static inline bool
jz_is_space(char c)
{
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static inline bool
jz_is_newline(char c)
{
  return c == '\n';
}

static inline bool
jz_is_ident_start(char c)
{
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static inline bool
jz_is_digit(char c)
{
  return c >= '0' && c <= '9';
}

static inline bool
jz_is_ident_char(char c)
{
  return jz_is_ident_start(c) || jz_is_digit(c);
}

static inline jz_token
jz_token_make(jz_token_kind kind)
{
  return (jz_token){.kind = kind};
}

static inline jz_token
jz_token_make_ident(const char* start, size_t length)
{
  jz_token token = jz_token_make(JZ_TOKEN_IDENT);
  token.ident.start = start;
  token.ident.length = length;
  token.ident.id = jz_id_of_text(start, length);
  return token;
}

static inline jz_token
jz_token_make_keyword(jz_token_keyword keyword)
{
  jz_token token = jz_token_make(JZ_TOKEN_KEYWORD);
  token.keyword = keyword;
  return token;
}

static inline jz_token_keyword
jz_match_keyword(const char* start, size_t length)
{
  size_t count = jz_token_keyword_count();
  for (size_t i = 1; i < count; ++i) {
    const char* spelling = jz_token_keyword_spelling((jz_token_keyword)i);
    if (strlen(spelling) == length && memcmp(start, spelling, length) == 0) {
      return (jz_token_keyword)i;
    }
  }

  return JZ_TOKEN_KEYWORD_INVALID;
}

/* The number doesn't fit if the token is invalid */
static inline jz_token
jz_token_make_number(const char* start, size_t length, int base, bool is_float)
{
  char buf[64];
  size_t used = 0;
  for (size_t i = 0; i < length; ++i) {
    if (used + 1 == sizeof(buf)) {
      return jz_token_make(JZ_TOKEN_INVALID);
    }
    if (start[i] != '_') {
      buf[used++] = start[i];
    }
  }

  buf[used] = 0;
  char* end;
  errno = 0;

  if (is_float) {
    float f32 = strtof(buf, &end);
    if (errno == ERANGE || end != buf + used) {
      return jz_token_make(JZ_TOKEN_INVALID);
    }

    jz_token token = jz_token_make(JZ_TOKEN_NUMBER_F32);
    token.f32 = f32;
    return token;
  }

  unsigned long long i32 = strtoull(buf, &end, base);
  if (errno == ERANGE || i32 > (uint32_t)INT32_MAX + 1 || end != buf + used) {
    return jz_token_make(JZ_TOKEN_INVALID);
  }

  jz_token token = jz_token_make(JZ_TOKEN_NUMBER_I32);
  token.i32 = i32 > INT32_MAX ? INT32_MIN : (int32_t)i32;
  return token;
}

static inline jz_token
jz_token_make_punct(jz_token_punct punct)
{
  jz_token token = jz_token_make(JZ_TOKEN_PUNCT);
  token.punct = punct;
  return token;
}

static inline size_t
jz_match_punct(const char* s, jz_token_punct* out)
{
  size_t best = 0;
  size_t count = jz_token_punct_count();
  for (size_t i = 1; i < count; ++i) {
    const char* spelling = jz_token_punct_spelling((jz_token_punct)i);
    size_t length = strlen(spelling);
    if (length > best && strncmp(s, spelling, length) == 0) {
      best = length;
      *out = (jz_token_punct)i;
    }
  }
  return best;
}

static inline const char*
jz_lexer_cursor(const jz_lexer* lexer)
{
  return lexer->input + lexer->offset;
}

static inline void
jz_lexer_advance(jz_lexer* lexer)
{
  char c = *jz_lexer_cursor(lexer);
  if (jz_is_newline(c)) {
    ++lexer->line;
    lexer->column = 1;
  } else if (!jz_utf8_is_continuation(c)) {
    /* Columns count characters, not bytes */
    ++lexer->column;
  }
  ++lexer->offset;
}

static inline void
jz_lexer_skip(jz_lexer* lexer, bool (*pred)(char c))
{
  for (;;) {
    char c = *jz_lexer_cursor(lexer);
    if (!c || !pred(c)) {
      break;
    }
    jz_lexer_advance(lexer);
  }
}

static void
jz_lexer_error(const jz_lexer* lexer, const char* message)
{
  snprintf(lexer->error->message, sizeof(lexer->error->message), "%s",
           message);
  lexer->error->line = lexer->line;
  lexer->error->column = lexer->column;
}

static inline bool
jz_is_quote(char c)
{
  return c == '"';
}

static inline bool
jz_is_string_char(char c)
{
  return c && !jz_is_quote(c) && !jz_is_newline(c);
}

/* `\u{1F3AE}`. Returns the size of the escape sequence, or 0 */
static size_t
jz_match_unicode_escape(const char* s, uint32_t* out)
{
  if (s[2] != '{') {
    return 0;
  }

  static const char hex[] = "0123456789abcdef";
  uint32_t c = 0;
  size_t i = 3;
  for (; i < 9 && s[i] && s[i] != '}'; ++i) {
    char lower = s[i] >= 'A' && s[i] <= 'F' ? (char)(s[i] - 'A' + 'a') : s[i];
    const char* digit = strchr(hex, lower);
    if (!digit) {
      return 0;
    }
    c = c * 16 + (uint32_t)(digit - hex);
  }

  *out = c;
  return i > 3 && s[i] == '}' ? i + 1 : 0;
}

/* Returns the size of what it writes, or 0 after an error */
static size_t
jz_lexer_escape(jz_lexer* lexer, char* out)
{
  const char* cur = jz_lexer_cursor(lexer);
  size_t length = 2;
  size_t size = 1;
  switch (cur[1]) {
    case 'n':
      *out = '\n';
      break;
    case 't':
      *out = '\t';
      break;
    case 'r':
      *out = '\r';
      break;
    case '"':
    case '\\':
      *out = cur[1];
      break;
    case 'u': {
      uint32_t c = 0;
      length = jz_match_unicode_escape(cur, &c);
      /* Strings of the syntax tree end with a zero, so they can't have one */
      size = length && c ? jz_utf8_encode(c, out) : 0;
      if (!size) {
        jz_lexer_error(lexer, length ? "Invalid character in `\\u{...}`"
                                     : "Expected `\\u{...}` with 1 to 6 hex "
                                       "digits");
        return 0;
      }
      break;
    }
    case 0:
    case '\n':
      jz_lexer_error(lexer, "Unterminated string");
      return 0;
    default: {
      uint32_t c;
      char message[96];
      snprintf(message, sizeof(message),
               "Unknown escape sequence `\\%.*s`, use `\\\\` for a backslash",
               (int)jz_utf8_decode(cur + 1, &c), cur + 1);
      jz_lexer_error(lexer, message);
      return 0;
    }
  }

  for (size_t i = 0; i < length; ++i) {
    jz_lexer_advance(lexer);
  }
  return size;
}

static jz_token
jz_lexer_string(jz_lexer* lexer)
{
  jz_lexer_advance(lexer);
  const char* start = jz_lexer_cursor(lexer);

  /* No escape sequence is shorter than what it stands for */
  size_t capacity = 0;
  while (jz_is_string_char(start[capacity])) {
    bool is_pair = start[capacity] == '\\'
                && (jz_is_quote(start[capacity + 1])
                    || start[capacity + 1] == '\\');
    capacity += is_pair ? 2 : 1;
  }

  char* string = jz_malloc(capacity + 1);
  if (!string) {
    return jz_token_make(JZ_TOKEN_INVALID);
  }

  size_t length = 0;
  char c;
  while (jz_is_string_char(c = *jz_lexer_cursor(lexer))) {
    if (c == '\\') {
      size_t size = jz_lexer_escape(lexer, string + length);
      if (!size) {
        jz_free(string);
        return jz_token_make(JZ_TOKEN_INVALID);
      }
      length += size;
    } else {
      string[length++] = c;
      jz_lexer_advance(lexer);
    }
  }

  if (!jz_is_quote(c)) {
    jz_lexer_error(lexer, "Unterminated string");
    jz_free(string);
    return jz_token_make(JZ_TOKEN_INVALID);
  }

  jz_lexer_advance(lexer);
  string[length] = 0;
  jz_token token = jz_token_make(JZ_TOKEN_STRING);
  token.string = string;
  return token;
}

static inline bool
jz_is_hex_digit(char c)
{
  return jz_is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/* Digits that can have `_` between them. Returns false without a digit */
static bool
jz_lexer_digits(jz_lexer* lexer, bool (*is_digit)(char c))
{
  if (!is_digit(*jz_lexer_cursor(lexer))) {
    return false;
  }

  do {
    jz_lexer_skip(lexer, is_digit);
    const char* cur = jz_lexer_cursor(lexer);
    if (cur[0] != '_' || !is_digit(cur[1])) {
      return true;
    }
    jz_lexer_advance(lexer);
  } while (true);
}

static jz_token
jz_lexer_number(jz_lexer* lexer)
{
  const char* start = jz_lexer_cursor(lexer);
  bool is_hex = start[0] == '0' && (start[1] == 'x' || start[1] == 'X');
  bool is_float = false;
  bool ok = true;

  if (is_hex) {
    jz_lexer_advance(lexer);
    jz_lexer_advance(lexer);
    ok = jz_lexer_digits(lexer, jz_is_hex_digit);
  } else {
    jz_lexer_digits(lexer, jz_is_digit);
    const char* cur = jz_lexer_cursor(lexer);
    if (cur[0] == '.' && jz_is_digit(cur[1])) {
      is_float = true;
      jz_lexer_advance(lexer);
      jz_lexer_digits(lexer, jz_is_digit);
      cur = jz_lexer_cursor(lexer);
    }
    if (cur[0] == 'e' || cur[0] == 'E') {
      is_float = true;
      jz_lexer_advance(lexer);
      if (cur[1] == '-' || cur[1] == '+') {
        jz_lexer_advance(lexer);
      }
      ok = jz_lexer_digits(lexer, jz_is_digit);
    }
  }

  const char* end = jz_lexer_cursor(lexer);
  if (!ok || jz_is_ident_char(*end)) {
    jz_lexer_error(lexer, "Invalid number literal");
    return jz_token_make(JZ_TOKEN_INVALID);
  }

  jz_token token = jz_token_make_number(start, (size_t)(end - start),
                                        is_hex ? 16 : 10, is_float);
  if (token.kind == JZ_TOKEN_INVALID) {
    jz_lexer_error(lexer, is_float ? "The number doesn't fit into a float"
                                   : "The number doesn't fit into an int");
  }
  return token;
}

static inline jz_token
jz_lexer_scan(jz_lexer* lexer)
{
  const char* cur = jz_lexer_cursor(lexer);
  if (!*cur) {
    return jz_token_make(JZ_TOKEN_EOF);
  }

  if (jz_is_ident_start(*cur)) {
    jz_lexer_skip(lexer, jz_is_ident_char);
    size_t length = jz_lexer_cursor(lexer) - cur;
    jz_token_keyword keyword = jz_match_keyword(cur, length);
    if (keyword != JZ_TOKEN_KEYWORD_INVALID) {
      return jz_token_make_keyword(keyword);
    }
    return jz_token_make_ident(cur, length);
  }

  if (jz_is_digit(cur[0]) || (cur[0] == '.' && jz_is_digit(cur[1]))) {
    return jz_lexer_number(lexer);
  }

  jz_token_punct punct;
  size_t punct_length = jz_match_punct(cur, &punct);
  if (punct_length) {
    for (size_t i = 0; i < punct_length; ++i) {
      jz_lexer_advance(lexer);
    }
    return jz_token_make_punct(punct);
  }

  if (jz_is_quote(*cur)) {
    return jz_lexer_string(lexer);
  }

  /* Only strings and comments can have characters that aren't ASCII */
  char message[96] = "Unexpected character";
  uint32_t c;
  size_t size = jz_utf8_decode(cur, &c);
  if (size > 1) {
    snprintf(message, sizeof(message),
             "Unexpected character `%.*s`, names can only have ASCII letters",
             (int)size, cur);
  }
  jz_lexer_error(lexer, message);
  return jz_token_make(JZ_TOKEN_INVALID);
}

static bool
jz_is_not_newline(char c)
{
  return !jz_is_newline(c);
}

static inline bool
jz_lexer_skip_comment(jz_lexer* lexer)
{
  const char* cur = jz_lexer_cursor(lexer);
  if (cur[0] == '/' && cur[1] == '/') {
    jz_lexer_skip(lexer, jz_is_not_newline);
    return true;
  }
  return false;
}

static inline jz_token
jz_lexer_next(jz_lexer* lexer)
{
  do {
    jz_lexer_skip(lexer, jz_is_space);
  } while (jz_lexer_skip_comment(lexer));

  size_t line = lexer->line;
  size_t column = lexer->column;

  jz_token token = jz_lexer_scan(lexer);
  token.file = lexer->file;
  token.line = line;
  token.column = column;
  token.end_column = lexer->column;
  return token;
}

/* Everything after the lexer relies on valid UTF-8 */
static bool
jz_lexer_validate(jz_lexer lexer)
{
  const char* text = jz_lexer_cursor(&lexer);
  uint32_t c;
  size_t size;
  while ((size = jz_utf8_decode(text, &c)) > 0) {
    text += size;
  }

  if (!*text) {
    return true;
  }

  while (jz_lexer_cursor(&lexer) < text) {
    jz_lexer_advance(&lexer);
  }
  jz_lexer_error(&lexer, "Invalid UTF-8");
  return false;
}

static inline bool
jz_token_array_reserve_one(jz_token_array* tokens)
{
  jz_token* items = jz_grow(tokens->items, &tokens->capacity,
                            tokens->count + 1, sizeof(*items));
  if (!items) {
    return false;
  }

  tokens->items = items;
  return true;
}

bool
jz_tokenize(jz_token_array* out,
            const char* input,
            const char* file,
            jz_syntax_error* error)
{
  *out = (jz_token_array){0};
  *error = (jz_syntax_error){0};

  jz_lexer lexer = {
    .input = input,
    .file = file,
    .error = error,
    .offset = 0,
    .line = 1,
    .column = 1,
  };

  /* Some editors start files with a byte order mark */
  if (strncmp(input, JZ_UTF8_BOM, strlen(JZ_UTF8_BOM)) == 0) {
    lexer.offset = strlen(JZ_UTF8_BOM);
  }

  if (!jz_lexer_validate(lexer)) {
    return false;
  }

  while (jz_token_array_reserve_one(out)) {
    jz_token token = jz_lexer_next(&lexer);
    if (token.kind == JZ_TOKEN_INVALID) {
      break;
    }

    out->items[out->count++] = token;
    if (token.kind == JZ_TOKEN_EOF) {
      return true;
    }
  }

  jz_token_array_clear(out);
  return false;
}
