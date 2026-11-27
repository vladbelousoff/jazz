#include "jz_lexer.h"

#include "jz_list.h"
#include "jz_memory.h"
#include "jz_token.h"

typedef struct
{
  const char* input;
  size_t offset;
  size_t line;
  size_t column;
} jz_lexer;

static inline int
jz_whitespace(char c)
{
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static inline int
jz_newline(char c)
{
  return c == '\n';
}

static inline int
jz_alpha(char c)
{
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static inline int
jz_digit(char c)
{
  return c >= '0' && c <= '9';
}

static inline int
jz_alnum(char c)
{
  return jz_alpha(c) || jz_digit(c);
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

static inline const char*
jz_lexer_cursor(const jz_lexer* lexer)
{
  return lexer->input + lexer->offset;
}

static inline void
jz_lexer_advance(jz_lexer* lexer)
{
  if (jz_newline(lexer->input[lexer->offset])) {
    ++lexer->line;
    lexer->column = 1;
  } else {
    ++lexer->column;
  }
  ++lexer->offset;
}

static inline size_t
jz_lexer_skip_while(jz_lexer* lexer, int (*pred)(char c))
{
  size_t start = lexer->offset;
  while (lexer->input[lexer->offset] && pred(lexer->input[lexer->offset]))
    jz_lexer_advance(lexer);

  return lexer->offset - start;
}

static inline jz_token*
jz_lexer_scan(jz_lexer* lexer)
{
  const char* cur = jz_lexer_cursor(lexer);

  if (!*cur) {
    return jz_token_new(JZ_TOKEN_EOF);
  }

  if (jz_alpha(*cur)) {
    size_t length = jz_lexer_skip_while(lexer, jz_alnum);
    return jz_token_new_ident(cur, length);
  }

  if (jz_digit(*cur)) {
    size_t length = jz_lexer_skip_while(lexer, jz_digit);
    return jz_token_new_number(cur, length);
  }

  return NULL;
}

static inline jz_token*
jz_lexer_next(jz_lexer* lexer)
{
  (void)jz_lexer_skip_while(lexer, jz_whitespace);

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
    if (!token)
      return -1;
    jz_list_add_tail(&out->tokens, &token->link);
    if (token->kind == JZ_TOKEN_EOF)
      return 0;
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
