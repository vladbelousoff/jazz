#include "jz_token.h"

#include <stdio.h>

#include "jz_memory.h"
#include "jz_utf8.h"
#include "jz_util.h"

static const char* const jz_token_punct_spellings[] = {
  [JZ_TOKEN_PUNCT_INVALID] = NULL,
  [JZ_TOKEN_PUNCT_PLUS] = "+",
  [JZ_TOKEN_PUNCT_MINUS] = "-",
  [JZ_TOKEN_PUNCT_STAR] = "*",
  [JZ_TOKEN_PUNCT_SLASH] = "/",
  [JZ_TOKEN_PUNCT_PERCENT] = "%",
  [JZ_TOKEN_PUNCT_EQUAL] = "=",
  [JZ_TOKEN_PUNCT_PLUS_EQUAL] = "+=",
  [JZ_TOKEN_PUNCT_MINUS_EQUAL] = "-=",
  [JZ_TOKEN_PUNCT_STAR_EQUAL] = "*=",
  [JZ_TOKEN_PUNCT_SLASH_EQUAL] = "/=",
  [JZ_TOKEN_PUNCT_PERCENT_EQUAL] = "%=",
  [JZ_TOKEN_PUNCT_EQUAL_EQUAL] = "==",
  [JZ_TOKEN_PUNCT_BANG_EQUAL] = "!=",
  [JZ_TOKEN_PUNCT_LESS] = "<",
  [JZ_TOKEN_PUNCT_GREATER] = ">",
  [JZ_TOKEN_PUNCT_LESS_EQUAL] = "<=",
  [JZ_TOKEN_PUNCT_GREATER_EQUAL] = ">=",
  [JZ_TOKEN_PUNCT_BANG] = "!",
  [JZ_TOKEN_PUNCT_AMP_AMP] = "&&",
  [JZ_TOKEN_PUNCT_PIPE_PIPE] = "||",
  [JZ_TOKEN_PUNCT_DOT] = ".",
  [JZ_TOKEN_PUNCT_COLON] = ":",
  [JZ_TOKEN_PUNCT_COMMA] = ",",
  [JZ_TOKEN_PUNCT_SEMICOLON] = ";",
  [JZ_TOKEN_PUNCT_LPAREN] = "(",
  [JZ_TOKEN_PUNCT_RPAREN] = ")",
  [JZ_TOKEN_PUNCT_LBRACKET] = "[",
  [JZ_TOKEN_PUNCT_RBRACKET] = "]",
  [JZ_TOKEN_PUNCT_LBRACE] = "{",
  [JZ_TOKEN_PUNCT_RBRACE] = "}",
  [JZ_TOKEN_PUNCT_DOT_DOT] = "..",
  [JZ_TOKEN_PUNCT_ARROW] = "->",
  [JZ_TOKEN_PUNCT_FAT_ARROW] = "=>",
  [JZ_TOKEN_PUNCT_QUESTION] = "?",
  [JZ_TOKEN_PUNCT_QUESTION_QUESTION] = "??",
};

size_t
jz_token_punct_count(void)
{
  return jz_countof(jz_token_punct_spellings);
}

const char*
jz_token_punct_spelling(jz_token_punct punct)
{
  return jz_token_punct_spellings[punct];
}

static const char* const jz_token_keyword_spellings[] = {
  [JZ_TOKEN_KEYWORD_INVALID] = NULL,
  [JZ_TOKEN_KEYWORD_LET] = "let",
  [JZ_TOKEN_KEYWORD_STRUCT] = "struct",
  [JZ_TOKEN_KEYWORD_IMPL] = "impl",
  [JZ_TOKEN_KEYWORD_RETURN] = "return",
  [JZ_TOKEN_KEYWORD_PACKAGE] = "package",
  [JZ_TOKEN_KEYWORD_IMPORT] = "import",
  [JZ_TOKEN_KEYWORD_EXPORT] = "export",
  [JZ_TOKEN_KEYWORD_ENUM] = "enum",
  [JZ_TOKEN_KEYWORD_TRAIT] = "trait",
  [JZ_TOKEN_KEYWORD_EXTERNAL] = "external",
  [JZ_TOKEN_KEYWORD_IF] = "if",
  [JZ_TOKEN_KEYWORD_ELSE] = "else",
  [JZ_TOKEN_KEYWORD_MATCH] = "match",
  [JZ_TOKEN_KEYWORD_FOR] = "for",
  [JZ_TOKEN_KEYWORD_IN] = "in",
  [JZ_TOKEN_KEYWORD_WHILE] = "while",
  [JZ_TOKEN_KEYWORD_BREAK] = "break",
  [JZ_TOKEN_KEYWORD_CONTINUE] = "continue",
  [JZ_TOKEN_KEYWORD_TRUE] = "true",
  [JZ_TOKEN_KEYWORD_FALSE] = "false",
  [JZ_TOKEN_KEYWORD_NULL] = "null",
};

size_t
jz_token_keyword_count(void)
{
  return jz_countof(jz_token_keyword_spellings);
}

const char*
jz_token_keyword_spelling(jz_token_keyword keyword)
{
  return jz_token_keyword_spellings[keyword];
}

const char*
jz_token_location(const jz_token* token, char* buffer, size_t size)
{
  snprintf(buffer, size, "%s%s%zu:%zu", token->file ? token->file : "",
           token->file ? ":" : "", token->line, token->column);
  return buffer;
}

/* Escaped again, so that messages stay on one line */
static void
jz_token_spell_string(const char* text, char* buffer, size_t size)
{
  size_t used = jz_utf8_format(buffer, size, "\"");
  size_t added = 1;
  while (*text && added > 0) {
    uint32_t c;
    size_t length = jz_utf8_decode(text, &c);
    const char* escaped = c == '\n' ? "\\n"
                        : c == '\t' ? "\\t"
                        : c == '\r' ? "\\r"
                        : c == '"'  ? "\\\""
                        : c == '\\' ? "\\\\"
                                    : NULL;
    added = escaped ? jz_utf8_format(buffer + used, size - used, "%s", escaped)
                    : jz_utf8_format(buffer + used, size - used, "%.*s",
                                     (int)length, text);
    used += added;
    text += length;
  }
  jz_utf8_format(buffer + used, size - used, "\"");
}

const char*
jz_token_spell(const jz_token* token, char* buffer, size_t size)
{
  switch (token->kind) {
    case JZ_TOKEN_IDENT:
      jz_utf8_format(buffer, size, "%.*s", (int)token->ident.length,
                     token->ident.start);
      break;
    case JZ_TOKEN_KEYWORD:
      snprintf(buffer, size, "%s", jz_token_keyword_spelling(token->keyword));
      break;
    case JZ_TOKEN_NUMBER_I32:
      snprintf(buffer, size, "%d", token->i32);
      break;
    case JZ_TOKEN_NUMBER_F32:
      snprintf(buffer, size, "%f", token->f32);
      break;
    case JZ_TOKEN_PUNCT:
      snprintf(buffer, size, "%s", jz_token_punct_spelling(token->punct));
      break;
    case JZ_TOKEN_STRING:
      jz_token_spell_string(token->string, buffer, size);
      break;
    case JZ_TOKEN_EOF:
    case JZ_TOKEN_INVALID:
    default:
      snprintf(buffer, size, "%s", "");
      break;
  }

  return buffer;
}

const char*
jz_token_format(const jz_token* token, char* buffer, size_t size)
{
  static const char* const prefixes[] = {
    [JZ_TOKEN_INVALID] = "?",
    [JZ_TOKEN_IDENT] = "I ",
    [JZ_TOKEN_KEYWORD] = "K ",
    [JZ_TOKEN_NUMBER_I32] = "N ",
    [JZ_TOKEN_NUMBER_F32] = "N ",
    [JZ_TOKEN_PUNCT] = "P ",
    [JZ_TOKEN_STRING] = "S ",
    [JZ_TOKEN_EOF] = "~",
  };

  int n = snprintf(buffer, size, "[%3zu:%-3zu] %s", token->line, token->column,
                   prefixes[token->kind]);
  if (n >= 0 && (size_t)n < size) {
    jz_token_spell(token, buffer + n, size - (size_t)n);
  }
  return buffer;
}

void
jz_token_array_clear(jz_token_array* tokens)
{
  for (size_t i = 0; i < tokens->count; ++i) {
    if (tokens->items[i].kind == JZ_TOKEN_STRING) {
      jz_free(tokens->items[i].string);
    }
  }

  if (tokens->items) {
    jz_free(tokens->items);
  }
  *tokens = (jz_token_array){0};
}
