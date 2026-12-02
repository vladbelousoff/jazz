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
  JZ_TOKEN_EOF,
} jz_token_kind;

typedef enum
{
  JZ_TOKEN_OP_PLUS,
  JZ_TOKEN_OP_MINUS,
  JZ_TOKEN_OP_STAR,
  JZ_TOKEN_OP_SLASH,
  JZ_TOKEN_OP_EQUAL,
} jz_token_op;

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
  };
} jz_token;

typedef struct
{
  jz_list_head tokens;
} jz_token_list;

const char*
jz_token_sprintf(const jz_token* token, char* buffer, size_t size);

