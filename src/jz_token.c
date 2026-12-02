#include "jz_token.h"

#include <stdio.h>

static const char*
jz_token_op_to_string(jz_token_op op)
{
  switch (op) {
    case JZ_TOKEN_OP_PLUS:
      return "+";
    case JZ_TOKEN_OP_MINUS:
      return "-";
    case JZ_TOKEN_OP_STAR:
      return "*";
    case JZ_TOKEN_OP_SLASH:
      return "/";
    case JZ_TOKEN_OP_EQUAL:
      return "=";
  }
  return "?";
}

const char*
jz_token_sprintf(const jz_token* token, char* buffer, size_t size)
{
  if (!buffer || size == 0) {
    return buffer;
  }

  int n = snprintf(buffer, size, "[%zu:%zu] ", token->line, token->column);
  if (n < 0 || (size_t)n >= size) {
    return buffer;
  }

  char* out = buffer + n;
  size_t left = size - (size_t)n;

  switch (token->kind) {
    case JZ_TOKEN_IDENT:
      snprintf(out, left, "IDENT(%.*s)",
               (int)token->ident.length,
               token->ident.start);
      break;
    case JZ_TOKEN_KEYWORD:
      snprintf(out, left, "KEYWORD(%s)", token->keyword);
      break;
    case JZ_TOKEN_NUMBER:
      snprintf(out, left, "NUMBER(%d)", (int)token->number);
      break;
    case JZ_TOKEN_OPERATOR:
      snprintf(out, left, "OPERATOR(%s)", jz_token_op_to_string(token->op));
      break;
    case JZ_TOKEN_EOF:
      snprintf(out, left, "EOF");
      break;
    case JZ_TOKEN_INVALID:
    default:
      snprintf(out, left, "INVALID");
      break;
  }

  return buffer;
}
