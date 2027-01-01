#pragma once

#include "jz.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef enum
{
  JZ_TOKEN_INVALID,
  JZ_TOKEN_IDENT,
  JZ_TOKEN_KEYWORD,
  JZ_TOKEN_NUMBER_I32,
  JZ_TOKEN_NUMBER_F32,
  JZ_TOKEN_PUNCT,
  JZ_TOKEN_STRING,
  JZ_TOKEN_EOF,
} jz_token_kind;

typedef enum
{
  JZ_TOKEN_PUNCT_INVALID,
  JZ_TOKEN_PUNCT_PLUS,
  JZ_TOKEN_PUNCT_MINUS,
  JZ_TOKEN_PUNCT_STAR,
  JZ_TOKEN_PUNCT_SLASH,
  JZ_TOKEN_PUNCT_PERCENT,
  JZ_TOKEN_PUNCT_EQUAL,
  JZ_TOKEN_PUNCT_PLUS_EQUAL,
  JZ_TOKEN_PUNCT_MINUS_EQUAL,
  JZ_TOKEN_PUNCT_STAR_EQUAL,
  JZ_TOKEN_PUNCT_SLASH_EQUAL,
  JZ_TOKEN_PUNCT_PERCENT_EQUAL,
  JZ_TOKEN_PUNCT_EQUAL_EQUAL,
  JZ_TOKEN_PUNCT_BANG_EQUAL,
  JZ_TOKEN_PUNCT_LESS,
  JZ_TOKEN_PUNCT_GREATER,
  JZ_TOKEN_PUNCT_LESS_EQUAL,
  JZ_TOKEN_PUNCT_GREATER_EQUAL,
  JZ_TOKEN_PUNCT_BANG,
  JZ_TOKEN_PUNCT_AMP_AMP,
  JZ_TOKEN_PUNCT_PIPE_PIPE,
  JZ_TOKEN_PUNCT_DOT,
  JZ_TOKEN_PUNCT_COLON,
  JZ_TOKEN_PUNCT_COLON_COLON,
  JZ_TOKEN_PUNCT_COMMA,
  JZ_TOKEN_PUNCT_SEMICOLON,
  JZ_TOKEN_PUNCT_LPAREN,
  JZ_TOKEN_PUNCT_RPAREN,
  JZ_TOKEN_PUNCT_LBRACKET,
  JZ_TOKEN_PUNCT_RBRACKET,
  JZ_TOKEN_PUNCT_LBRACE,
  JZ_TOKEN_PUNCT_RBRACE,
  JZ_TOKEN_PUNCT_DOT_DOT,
  JZ_TOKEN_PUNCT_ARROW,
  JZ_TOKEN_PUNCT_FAT_ARROW,
  JZ_TOKEN_PUNCT_QUESTION,
  JZ_TOKEN_PUNCT_QUESTION_QUESTION,
} jz_token_punct;

size_t
jz_token_punct_count(void);

const char*
jz_token_punct_spelling(jz_token_punct punct);

typedef enum
{
  JZ_TOKEN_KEYWORD_INVALID,
  JZ_TOKEN_KEYWORD_LET,
  JZ_TOKEN_KEYWORD_STRUCT,
  JZ_TOKEN_KEYWORD_IMPL,
  JZ_TOKEN_KEYWORD_RETURN,
  JZ_TOKEN_KEYWORD_PACKAGE,
  JZ_TOKEN_KEYWORD_IMPORT,
  JZ_TOKEN_KEYWORD_AS,
  JZ_TOKEN_KEYWORD_EXPORT,
  JZ_TOKEN_KEYWORD_ENUM,
  JZ_TOKEN_KEYWORD_TRAIT,
  JZ_TOKEN_KEYWORD_EXTERNAL,
  JZ_TOKEN_KEYWORD_IF,
  JZ_TOKEN_KEYWORD_ELSE,
  JZ_TOKEN_KEYWORD_MATCH,
  JZ_TOKEN_KEYWORD_FOR,
  JZ_TOKEN_KEYWORD_IN,
  JZ_TOKEN_KEYWORD_WHILE,
  JZ_TOKEN_KEYWORD_BREAK,
  JZ_TOKEN_KEYWORD_CONTINUE,
  JZ_TOKEN_KEYWORD_TRUE,
  JZ_TOKEN_KEYWORD_FALSE,
  JZ_TOKEN_KEYWORD_NULL,
} jz_token_keyword;

size_t
jz_token_keyword_count(void);

const char*
jz_token_keyword_spelling(jz_token_keyword keyword);

typedef struct
{
  jz_token_kind kind;
  const char* file; /* NULL for the script itself */
  size_t line;
  size_t column;
  size_t end_column; /* After the last character, tokens have one line */
  union
  {
    struct
    {
      const char* start;
      size_t length;
      jz_id id;
    } ident;
    jz_token_keyword keyword;
    int32_t i32; /* INT32_MIN for 2147483648, which needs a minus */
    float f32;
    jz_token_punct punct;
    char* string;
  };
} jz_token;

static inline bool
jz_token_is_punct(const jz_token* token, jz_token_punct punct)
{
  return token->kind == JZ_TOKEN_PUNCT && token->punct == punct;
}

static inline bool
jz_token_is_keyword(const jz_token* token, jz_token_keyword keyword)
{
  return token->kind == JZ_TOKEN_KEYWORD && token->keyword == keyword;
}

/* For an identifier. Compares the text, so other names can't be mixed up */
static inline bool
jz_ident_is(const jz_token* token, const char* name)
{
  return token->ident.length == strlen(name)
      && memcmp(token->ident.start, name, token->ident.length) == 0;
}

typedef struct
{
  jz_token* items;
  size_t count;
  size_t capacity;
} jz_token_array;

/* The message is empty when there was not enough memory */
typedef struct
{
  char message[256];
  size_t line;
  size_t column;
} jz_syntax_error;

const char*
jz_token_spell(const jz_token* token, char* buffer, size_t size);

void
jz_token_array_clear(jz_token_array* tokens);
