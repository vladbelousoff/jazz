#pragma once

#include <stddef.h>
#include <stdint.h>

#include "jz_list.h"

typedef enum
{
  JZ_TOKEN_INVALID,
  JZ_TOKEN_IDENT,
  JZ_TOKEN_KEYWORD,
  JZ_TOKEN_NUMBER,
  JZ_TOKEN_OPERATOR,
  JZ_TOKEN_BRACKET,
  JZ_TOKEN_EOF,
} jz_token_kind;

typedef enum
{
  JZ_TOKEN_OP_PLUS,
  JZ_TOKEN_OP_MINUS,
  JZ_TOKEN_OP_STAR,
  JZ_TOKEN_OP_SLASH,
  JZ_TOKEN_OP_PERCENT,
  JZ_TOKEN_OP_EQUAL,
  JZ_TOKEN_OP_PLUS_EQUAL,
  JZ_TOKEN_OP_MINUS_EQUAL,
  JZ_TOKEN_OP_STAR_EQUAL,
  JZ_TOKEN_OP_SLASH_EQUAL,
  JZ_TOKEN_OP_PERCENT_EQUAL,
  JZ_TOKEN_OP_EQUAL_EQUAL,
  JZ_TOKEN_OP_BANG_EQUAL,
  JZ_TOKEN_OP_LESS,
  JZ_TOKEN_OP_GREATER,
  JZ_TOKEN_OP_LESS_EQUAL,
  JZ_TOKEN_OP_GREATER_EQUAL,
  JZ_TOKEN_OP_BANG,
  JZ_TOKEN_OP_AMP_AMP,
  JZ_TOKEN_OP_PIPE_PIPE,
  JZ_TOKEN_OP_DOT,
  JZ_TOKEN_OP_COLON,
  JZ_TOKEN_OP_COMMA,
  JZ_TOKEN_OP_SEMICOLON,
} jz_token_op;

extern const char* const jz_token_op_spellings[];
extern const size_t jz_token_op_spellings_count;

typedef enum
{
  JZ_TOKEN_BRACKET_LPAREN,
  JZ_TOKEN_BRACKET_RPAREN,
  JZ_TOKEN_BRACKET_LSQUARE,
  JZ_TOKEN_BRACKET_RSQUARE,
  JZ_TOKEN_BRACKET_LCURLY,
  JZ_TOKEN_BRACKET_RCURLY,
} jz_token_bracket;

typedef struct
{
  jz_list_entry link;
  jz_token_kind kind;
  size_t line;
  size_t column;
  union
  {
    struct
    {
      const char* start;
      size_t length;
    } ident;
    const char* keyword;
    int32_t number;
    jz_token_op op;
    jz_token_bracket bracket;
  };
} jz_token;

typedef struct
{
  jz_list_head tokens;
} jz_token_list;

const char*
jz_token_format(const jz_token* token, char* buffer, size_t size);

