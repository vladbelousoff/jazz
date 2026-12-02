#include "jz_lexer.h"

#include "jz_list.h"
#include "jz_log.h"
#include "jz_memory.h"
#include "jz_token.h"

#include <string.h>

typedef struct
{
  const char* input;
  size_t offset;
  size_t line;
  size_t column;
} jz_lexer;

static inline int
jz_is_space(char c)
{
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static inline int
jz_is_newline(char c)
{
  return c == '\n';
}

static inline int
jz_is_ident_start(char c)
{
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static inline int
jz_is_digit(char c)
{
  return c >= '0' && c <= '9';
}

static inline int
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
jz_token_new_number(const char* start, size_t length)
{
  int32_t value = 0;
  for (size_t i = 0; i < length; ++i) {
    int32_t digit = start[i] - '0';
    if (value > (INT32_MAX - digit) / 10)
      return NULL;
    value *= 10;
    value += digit;
  }

  jz_token* token = jz_token_new(JZ_TOKEN_NUMBER);
  if (token) {
    token->number = value;
  }

  return token;
}

static inline jz_token*
jz_token_new_bracket(jz_token_bracket bracket)
{
  jz_token* token = jz_token_new(JZ_TOKEN_BRACKET);
  if (token) {
    token->bracket = bracket;
  }

  return token;
}

static inline int
jz_match_bracket(char c, jz_token_bracket* out)
{
  switch (c) {
    case '(':
      *out = JZ_TOKEN_BRACKET_LPAREN;
      return 1;
    case ')':
      *out = JZ_TOKEN_BRACKET_RPAREN;
      return 1;
    case '[':
      *out = JZ_TOKEN_BRACKET_LSQUARE;
      return 1;
    case ']':
      *out = JZ_TOKEN_BRACKET_RSQUARE;
      return 1;
    case '{':
      *out = JZ_TOKEN_BRACKET_LCURLY;
      return 1;
    case '}':
      *out = JZ_TOKEN_BRACKET_RCURLY;
      return 1;
  }
  return 0;
}

static inline jz_token*
jz_token_new_op(jz_token_op op)
{
  jz_token* token = jz_token_new(JZ_TOKEN_OPERATOR);
  if (token) {
    token->op = op;
  }

  return token;
}

static inline size_t
jz_match_op(const char* s, jz_token_op* out)
{
  size_t best = 0;
  for (size_t i = 0; i < jz_token_op_spellings_count; ++i) {
    size_t length = strlen(jz_token_op_spellings[i]);
    if (length > best && strncmp(s, jz_token_op_spellings[i], length) == 0) {
      best = length;
      *out = (jz_token_op)i;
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
jz_lexer_skip(jz_lexer* lexer, int (*pred)(char c))
{
  for (;;) {
    char c = *jz_lexer_cursor(lexer);
    if (!c || !pred(c)) {
      break;
    }
    jz_lexer_advance(lexer);
  }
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
    return jz_token_new_ident(cur, length);
  }

  if (jz_is_digit(*cur)) {
    jz_lexer_skip(lexer, jz_is_digit);
    size_t length = jz_lexer_cursor(lexer) - cur;
    return jz_token_new_number(cur, length);
  }

  jz_token_bracket bracket;
  if (jz_match_bracket(*cur, &bracket)) {
    jz_lexer_advance(lexer);
    return jz_token_new_bracket(bracket);
  }

  jz_token_op op;
  size_t op_length = jz_match_op(cur, &op);
  if (op_length) {
    for (size_t i = 0; i < op_length; ++i) {
      jz_lexer_advance(lexer);
    }
    return jz_token_new_op(op);
  }

  jz_log(JZ_LOG_ERR, "unknown character: offset %zu [%zu:%zu]",
         lexer->offset, lexer->line, lexer->column);
  return NULL;
}

static inline jz_token*
jz_lexer_next(jz_lexer* lexer)
{
  jz_lexer_skip(lexer, jz_is_space);

  size_t line = lexer->line;
  size_t column = lexer->column;

  jz_token* token = jz_lexer_scan(lexer);
  if (token) {
    token->line = line;
    token->column = column;
  }

  return token;
}

int
jz_tokenize(jz_token_list* out, const char* input)
{
  jz_list_init(&out->tokens);

  jz_lexer lexer = {
    .input = input,
    .offset = 0,
    .line = 1,
    .column = 1,
  };

  for (;;) {
    jz_token* token = jz_lexer_next(&lexer);
    if (!token) {
      jz_token_list_free(out);
      return 0;
    }

    jz_list_add_tail(&out->tokens, &token->link);
    if (token->kind == JZ_TOKEN_EOF) {
      return 1;
    }
  }
}

void
jz_token_list_free(jz_token_list* list)
{
  jz_list_entry* entry;
  jz_list_entry* safe;
  jz_list_for_each_safe(entry, safe, &list->tokens) {
    jz_token* token = jz_container_of(entry, jz_token, link);
    jz_list_remove(&token->link);
    jz_delete(token);
  }
}
