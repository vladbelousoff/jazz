#include "jz_lexer.h"

#include "jz_list.h"
#include "jz_log.h"
#include "jz_memory.h"
#include "jz_token.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
  const char* input;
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

static inline jz_token*
jz_token_new(jz_token_kind kind)
{
  jz_token* token = jz_malloc(sizeof(jz_token));
  if (token) {
    token->kind = kind;
  }

  return token;
}

static inline jz_token*
jz_token_new_ident(const char* start, size_t length)
{
  jz_token* token = jz_token_new(JZ_TOKEN_IDENT);
  if (token) {
    token->ident.start = start;
    token->ident.length = length;
  }

  return token;
}

static inline jz_token*
jz_token_new_keyword(jz_token_keyword keyword)
{
  jz_token* token = jz_token_new(JZ_TOKEN_KEYWORD);
  if (token) {
    token->keyword = keyword;
  }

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

static inline jz_token*
jz_token_new_number(const char* start, size_t length, bool is_float)
{
  char buf[64];
  if (length >= sizeof(buf)) {
    return NULL;
  }

  memcpy(buf, start, length);
  buf[length] = 0;

  char* end;
  errno = 0;

  if (is_float) {
    float f32 = strtof(buf, &end);
    if (errno == ERANGE || end != buf + length) {
      return NULL;
    }

    jz_token* token = jz_token_new(JZ_TOKEN_NUMBER_F32);
    if (token) {
      token->f32 = f32;
    }
    return token;
  }

  long i32 = strtol(buf, &end, 10);
  if (errno == ERANGE || i32 > INT32_MAX || end != buf + length) {
    return NULL;
  }

  jz_token* token = jz_token_new(JZ_TOKEN_NUMBER_I32);
  if (token) {
    token->i32 = (int32_t)i32;
  }
  return token;
}

static inline jz_token*
jz_token_new_punct(jz_token_punct punct)
{
  jz_token* token = jz_token_new(JZ_TOKEN_PUNCT);
  if (token) {
    token->punct = punct;
  }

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
  } else {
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

static inline bool
jz_is_quote(char c)
{
  return c == '"';
}

static inline bool
jz_is_not_quote(char c)
{
  return !jz_is_quote(c);
}

static inline jz_token*
jz_token_new_string(const char* start, size_t length)
{
  jz_token* token = jz_token_new(JZ_TOKEN_STRING);
  if (token) {
    char* string = jz_malloc(length + 1);
    strncpy(string, start, length);
    string[length] = 0;
    token->string = string;
  }

  return token;
}

static inline jz_token*
jz_lexer_scan(jz_lexer* lexer)
{
  const char* cur = jz_lexer_cursor(lexer);
  if (!*cur) {
    return jz_token_new(JZ_TOKEN_EOF);
  }

  if (jz_is_ident_start(*cur)) {
    jz_lexer_skip(lexer, jz_is_ident_char);
    size_t length = jz_lexer_cursor(lexer) - cur;
    jz_token_keyword keyword = jz_match_keyword(cur, length);
    if (keyword != JZ_TOKEN_KEYWORD_INVALID) {
      return jz_token_new_keyword(keyword);
    }
    return jz_token_new_ident(cur, length);
  }

  if (jz_is_digit(cur[0]) || (cur[0] == '.' && jz_is_digit(cur[1]))) {
    jz_lexer_skip(lexer, jz_is_digit);
    bool is_float = false;
    const char* dot = jz_lexer_cursor(lexer);
    if (dot[0] == '.' && jz_is_digit(dot[1])) {
      is_float = true;
      jz_lexer_advance(lexer);
      jz_lexer_skip(lexer, jz_is_digit);
    }
    size_t length = jz_lexer_cursor(lexer) - cur;
    jz_token* token = jz_token_new_number(cur, length, is_float);
    if (!token) {
      jz_log(JZ_LOG_ERR, "Invalid number literal at %zu:%zu (offset %zu)",
             lexer->line, lexer->column, lexer->offset);
    }
    return token;
  }

  jz_token_punct punct;
  size_t punct_length = jz_match_punct(cur, &punct);
  if (punct_length) {
    for (size_t i = 0; i < punct_length; ++i) {
      jz_lexer_advance(lexer);
    }
    return jz_token_new_punct(punct);
  }

  if (jz_is_quote(*cur)) {
    jz_lexer_advance(lexer);
    const char* start = jz_lexer_cursor(lexer);
    jz_lexer_skip(lexer, jz_is_not_quote);
    size_t length = jz_lexer_cursor(lexer) - start;
    if (!*jz_lexer_cursor(lexer)) {
      jz_log(JZ_LOG_ERR, "Unterminated string at %zu:%zu (offset %zu)",
             lexer->line, lexer->column, lexer->offset);
      return NULL;
    }
    jz_lexer_advance(lexer);
    return jz_token_new_string(start, length);
  }

  jz_log(JZ_LOG_ERR, "Unexpected character at %zu:%zu (offset %zu)",
         lexer->line, lexer->column, lexer->offset);
  return NULL;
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

static inline jz_token*
jz_lexer_next(jz_lexer* lexer)
{
  do {
    jz_lexer_skip(lexer, jz_is_space);
  } while (jz_lexer_skip_comment(lexer));

  size_t line = lexer->line;
  size_t column = lexer->column;

  jz_token* token = jz_lexer_scan(lexer);
  if (token) {
    token->line = line;
    token->column = column;
  }

  return token;
}

bool
jz_tokenize(jz_token_list* out, const char* input)
{
  jz_list_init(&out->head);

  jz_lexer lexer = {
    .input = input,
    .offset = 0,
    .line = 1,
    .column = 1,
  };

  for (;;) {
    jz_token* token = jz_lexer_next(&lexer);
    if (!token) {
      jz_token_list_clear(out);
      return false;
    }

    jz_list_add_tail(&out->head, &token->link);
    if (token->kind == JZ_TOKEN_EOF) {
      return true;
    }
  }
}
