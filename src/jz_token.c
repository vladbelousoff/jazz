#include "jz_token.h"

#include <stdio.h>

#include "jz_util.h"

// clang-format off
const char* const jz_token_op_spellings[] = {
  "+",  "-",  "*",  "/",  "%",  "=",
  "+=", "-=", "*=", "/=", "%=",
  "==", "!=", "<",  ">",  "<=", ">=",
  "!",  "&&", "||",
  ".",  ":",  ",",  ";",
};
// clang-format on

const size_t jz_token_op_spellings_count = jz_countof(jz_token_op_spellings);

static const char*
jz_token_op_spelling(jz_token_op op)
{
  return jz_token_op_spellings[op];
}

static const char*
jz_token_bracket_spelling(jz_token_bracket bracket)
{
  switch (bracket) {
    case JZ_TOKEN_BRACKET_LPAREN:
      return "(";
    case JZ_TOKEN_BRACKET_RPAREN:
      return ")";
    case JZ_TOKEN_BRACKET_LSQUARE:
      return "[";
    case JZ_TOKEN_BRACKET_RSQUARE:
      return "]";
    case JZ_TOKEN_BRACKET_LCURLY:
      return "{";
    case JZ_TOKEN_BRACKET_RCURLY:
      return "}";
  }
  return "?";
}

const char*
jz_token_format(const jz_token* token, char* buffer, size_t size)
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
      snprintf(out, left, "OPERATOR(%s)", jz_token_op_spelling(token->op));
      break;
    case JZ_TOKEN_BRACKET:
      snprintf(out, left, "BRACKET(%s)",
               jz_token_bracket_spelling(token->bracket));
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
