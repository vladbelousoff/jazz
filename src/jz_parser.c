#include "jz_parser.h"

#include "jz_arena.h"
#include "jz_grammar.h"
#include "jz_token.h"
#include "jz_utf8.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*
 * How deep the nodes can be nested. Everything that visits the tree calls
 * itself for each level, and some threads have a stack of only 1 MB.
 */
#define JZ_MAX_DEPTH 400

/*
 * A function that parses something returns NULL in two cases. Either it didn't
 * start here, and the parser hasn't moved, or `failed` is set and everything
 * ends.
 */
typedef struct
{
  jz_arena* arena;
  const jz_token* first;
  const jz_token* current;
  uint32_t depth;
  jz_syntax_error* error;
  bool failed;
} jz_parser;

static void
jz_parser_fail_at(jz_parser* parser,
                  size_t line,
                  size_t column,
                  const char* fmt,
                  ...)
{
  if (parser->failed) {
    return;
  }

  va_list ap;
  va_start(ap, fmt);
  jz_utf8_format_args(parser->error->message, sizeof(parser->error->message),
                      fmt, ap);
  va_end(ap);
  parser->error->line = line;
  parser->error->column = column;
  parser->failed = true;
}

#define jz_parser_fail(parser, token, ...)                                 \
  jz_parser_fail_at((parser), (token)->line, (token)->column, __VA_ARGS__)

/* An empty message means that there was not enough memory */
static void*
jz_parser_alloc(jz_parser* parser, size_t size)
{
  void* ptr = jz_arena_alloc(parser->arena, size);
  parser->failed |= !ptr;
  return ptr;
}

static jz_ast_node*
jz_ast_node_new(jz_parser* parser, jz_ast_node_kind kind)
{
  jz_ast_node* node = jz_parser_alloc(parser, sizeof(*node));
  if (node) {
    *node = (jz_ast_node){.kind = kind};
  }

  return node;
}

static jz_ast_node*
jz_ast_node_new_token(jz_parser* parser, const jz_token* token)
{
  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_TOKEN);
  if (node) {
    node->token = token;
  }

  return node;
}

static jz_ast_node*
jz_ast_node_new_rule(jz_parser* parser, jz_rule_name rule)
{
  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_RULE);
  if (node) {
    node->rule = rule;
  }

  return node;
}

static void
jz_parser_check_depth(jz_parser* parser, uint32_t height)
{
  if (parser->depth + height > JZ_MAX_DEPTH) {
    jz_parser_fail(parser, parser->current,
                   "The code is nested too deeply, split it into parts");
  }
}

/* Call this for every node below another one. Returns false after an error */
static bool
jz_parser_adopt(jz_parser* parser, jz_ast_node* parent, const jz_ast_node* node)
{
  if (!node) {
    return false;
  }

  if (node->height >= parent->height) {
    parent->height = node->height + 1;
    jz_parser_check_depth(parser, parent->height);
  }

  return !parser->failed;
}

static bool
jz_parser_add(jz_parser* parser,
              jz_ast_node* parent,
              jz_ast_nodes* nodes,
              jz_ast_node* node)
{
  if (!jz_parser_adopt(parser, parent, node)) {
    return false;
  }

  if (nodes->last) {
    nodes->last->next = node;
  } else {
    nodes->first = node;
  }

  nodes->last = node;
  return true;
}

static inline bool
jz_parser_add_child(jz_parser* parser, jz_ast_node* parent, jz_ast_node* node)
{
  return jz_parser_add(parser, parent, &parent->children, node);
}

/* The last token is the end of the file, and nothing goes past it */
static inline const jz_token*
jz_parser_advance(jz_parser* parser)
{
  const jz_token* token = parser->current;
  parser->current += token->kind != JZ_TOKEN_EOF;
  return token;
}

static bool
jz_token_matches(const jz_token* token, jz_grammar_item item)
{
  if (item.punct) {
    return jz_token_is_punct(token, item.punct);
  }

  if (item.keyword) {
    return jz_token_is_keyword(token, item.keyword);
  }

  return token->kind == item.token
      || (item.flags & JZ_ANY_NAME && token->kind == JZ_TOKEN_KEYWORD);
}

/* Keywords can be the names of fields. The tree only has identifiers there */
static const jz_token*
jz_parser_rename(jz_parser* parser, const jz_token* token)
{
  if (token->kind != JZ_TOKEN_KEYWORD) {
    return token;
  }

  jz_token* name = jz_parser_alloc(parser, sizeof(*name));
  if (!name) {
    return NULL;
  }

  const char* text = jz_token_keyword_spelling(token->keyword);
  *name = *token;
  name->kind = JZ_TOKEN_IDENT;
  name->ident.start = text;
  name->ident.length = strlen(text);
  name->ident.id = jz_id_of(text);
  return name;
}

static jz_ast_node*
jz_parse_token(jz_parser* parser, jz_grammar_item item)
{
  if (!jz_token_matches(parser->current, item)) {
    return NULL;
  }

  const jz_token* token = jz_parser_advance(parser);
  if (item.flags & JZ_ANY_NAME) {
    token = jz_parser_rename(parser, token);
  }

  return token ? jz_ast_node_new_token(parser, token) : NULL;
}

static inline jz_ast_node*
jz_parse_punct(jz_parser* parser, jz_token_punct punct)
{
  return jz_parse_token(parser, (jz_grammar_item){.punct = punct});
}

/* Error messages */

static size_t
jz_describe_item(jz_grammar_item item, char* buffer, size_t size)
{
  while (item.rule) {
    switch (item.rule) {
      case JZ_RULE_EXPRESSION:
      case JZ_RULE_HEAD_EXPRESSION:
        return jz_utf8_format(buffer, size, "an expression");
      case JZ_RULE_TYPE:
        return jz_utf8_format(buffer, size, "a type");
      case JZ_RULE_PATTERN:
        return jz_utf8_format(buffer, size, "a pattern");
      case JZ_RULE_FIELD_INIT:
        return jz_utf8_format(buffer, size, "a name");
      default:
        item = jz_grammar_lookup(item.rule)[0];
        break;
    }
  }

  const char* spelling = item.punct   ? jz_token_punct_spelling(item.punct)
                       : item.keyword ? jz_token_keyword_spelling(item.keyword)
                                      : NULL;
  return spelling ? jz_utf8_format(buffer, size, "`%s`", spelling)
                  : jz_utf8_format(buffer, size, "a name");
}

static void
jz_parser_unexpected(jz_parser* parser)
{
  if (jz_token_is_keyword(parser->current, JZ_TOKEN_KEYWORD_IMPORT)) {
    jz_parser_fail(parser, parser->current,
                   "Imports must be at the top of the file");
    return;
  }

  char buffer[192];
  jz_parser_fail(parser, parser->current, "Unexpected token `%s`",
                 jz_token_spell(parser->current, buffer, sizeof(buffer)));
}

/* `f<?T>()` and `f<T>()` stop where an expression should be */
static bool
jz_is_generic_call(const jz_parser* parser)
{
  const jz_token* token = parser->current;
  size_t index = (size_t)(token - parser->first);
  return (index > 0 && jz_token_is_punct(token, JZ_TOKEN_PUNCT_QUESTION)
          && jz_token_is_punct(token - 1, JZ_TOKEN_PUNCT_LESS))
      || (index > 1 && jz_token_is_punct(token, JZ_TOKEN_PUNCT_RPAREN)
          && jz_token_is_punct(token - 1, JZ_TOKEN_PUNCT_LPAREN)
          && jz_token_is_punct(token - 2, JZ_TOKEN_PUNCT_GREATER));
}

/* If the next line is the problem, something is missing at the end of this one */
static void
jz_parser_expected(jz_parser* parser, const char* what)
{
  const jz_token* token = parser->current;
  if (token == parser->first) {
    jz_parser_unexpected(parser);
    return;
  }

  if (jz_is_generic_call(parser)) {
    jz_parser_fail(parser, token - 1,
                   "Types need `::` before them, like in `first::<int>(x)`");
    return;
  }

  const jz_token* last = token - 1;
  bool same_line = last->line == token->line;
  char text[128];
  jz_parser_fail_at(
    parser, last->line, same_line ? token->column : last->end_column,
    last->kind == JZ_TOKEN_STRING ? "Expected %s after the string"
                                  : "Expected %s after `%s`",
    what, jz_token_spell(last, text, sizeof(text)));
}

static bool
jz_is_assignment(const jz_token* token)
{
  return token->kind == JZ_TOKEN_PUNCT && token->punct >= JZ_TOKEN_PUNCT_EQUAL
      && token->punct <= JZ_TOKEN_PUNCT_PERCENT_EQUAL;
}

/* Mistakes that deserve more than to say which token is missing */
static bool
jz_parser_explain(jz_parser* parser, jz_grammar_item item, jz_rule_name rule)
{
  const jz_token* token = parser->current;
  if (token->kind == JZ_TOKEN_KEYWORD && item.token == JZ_TOKEN_IDENT) {
    jz_parser_fail(parser, token, "`%s` is a keyword, use another name",
                   jz_token_keyword_spelling(token->keyword));
  } else if (jz_is_assignment(token) && rule == JZ_RULE_EXPRESSION_STATEMENT) {
    jz_parser_fail(parser, token,
                   "Only variables can be assigned, arrays and structs never "
                   "change");
  } else if (jz_token_is_punct(token, JZ_TOKEN_PUNCT_EQUAL)
             && (rule == JZ_RULE_IF || rule == JZ_RULE_WHILE
                 || rule == JZ_RULE_GROUP)) {
    jz_parser_fail(parser, token, "`=` assigns a variable, compare with `==`");
  }

  return parser->failed;
}

/* None of the choices is here. The last one doesn't have JZ_OR */
static void
jz_parser_missing(jz_parser* parser,
                  const jz_grammar_item* choices,
                  jz_rule_name rule)
{
  const jz_grammar_item* last = choices;
  while (last->flags & JZ_OR) {
    ++last;
  }

  char text[128];
  size_t used = 0;
  if (rule == JZ_RULE_EXPORT) {
    jz_utf8_format(text, sizeof(text), "a declaration");
  } else if (!jz_parser_explain(parser, *last, rule)) {
    for (const jz_grammar_item* item = choices; item <= last; ++item) {
      used += jz_utf8_format(text + used, sizeof(text) - used, "%s",
                             item > choices ? " or " : "");
      used += jz_describe_item(*item, text + used, sizeof(text) - used);
    }
  }
  jz_parser_expected(parser, text);
}

/*
 * Something that repeats up to `close` has neither another item nor the end.
 * The items follow each other without a separator if there is none.
 */
static void
jz_parser_unclosed(jz_parser* parser,
                   const jz_token* open,
                   jz_grammar_item item,
                   jz_token_punct separator,
                   jz_token_punct close)
{
  const jz_token* token = parser->current;
  if (token->kind == JZ_TOKEN_EOF) {
    jz_parser_fail(parser, open, "This `%s` is never closed",
                   jz_token_punct_spelling(open->punct));
    return;
  }

  if (!separator) {
    jz_parser_unexpected(parser);
    return;
  }

  char text[128];
  size_t used;
  const jz_token* last = token - 1;
  if (last == open || jz_token_is_punct(last, separator)) {
    used = jz_describe_item(item, text, sizeof(text));
    while (item.rule && item.rule != JZ_RULE_EXPRESSION) {
      item = jz_grammar_lookup(item.rule)[0];
    }
    if (jz_parser_explain(parser, item, JZ_RULE_NULL)) {
      return;
    }
  } else {
    used = jz_utf8_format(text, sizeof(text), "`%s`",
                          jz_token_punct_spelling(separator));
  }
  jz_utf8_format(text + used, sizeof(text) - used, " or `%s`",
                 jz_token_punct_spelling(close));
  jz_parser_expected(parser, text);
}

/* Looking ahead */

/* The token after a name like `a.b.c`, or the same one without a name */
static const jz_token*
jz_skip_path(const jz_token* token)
{
  if (token->kind != JZ_TOKEN_IDENT) {
    return token;
  }

  ++token;
  while (jz_token_is_punct(token, JZ_TOKEN_PUNCT_DOT)
         && (token[1].kind == JZ_TOKEN_IDENT
             || token[1].kind == JZ_TOKEN_KEYWORD)) {
    token += 2;
  }

  return token;
}

/* Skips the brackets and what is in them. Returns NULL without the end */
static const jz_token*
jz_skip_brackets(const jz_token* token, jz_token_punct open, jz_token_punct close)
{
  size_t depth = 0;
  for (; token->kind != JZ_TOKEN_EOF; ++token) {
    if (jz_token_is_punct(token, open)) {
      ++depth;
    } else if (jz_token_is_punct(token, close)) {
      if (--depth == 0) {
        return token + 1;
      }
    } else if (jz_token_is_punct(token, JZ_TOKEN_PUNCT_SEMICOLON)
               || jz_token_is_punct(token, JZ_TOKEN_PUNCT_LBRACE)) {
      return NULL;
    }
  }

  return NULL;
}

/* Calls look the same up to what follows the `)` */
static bool
jz_is_function(const jz_token* token)
{
  ++token;
  if (jz_token_is_punct(token, JZ_TOKEN_PUNCT_LESS)) {
    token =
      jz_skip_brackets(token, JZ_TOKEN_PUNCT_LESS, JZ_TOKEN_PUNCT_GREATER);
  }
  if (!token || !jz_token_is_punct(token, JZ_TOKEN_PUNCT_LPAREN)) {
    return false;
  }

  token =
    jz_skip_brackets(token, JZ_TOKEN_PUNCT_LPAREN, JZ_TOKEN_PUNCT_RPAREN);
  return token
      && (jz_token_is_punct(token, JZ_TOKEN_PUNCT_LBRACE)
          || jz_token_is_punct(token, JZ_TOKEN_PUNCT_ARROW));
}

/* Also finds `(a) => ...`, so that the error is about the missing type */
static bool
jz_is_closure(const jz_token* token)
{
  if (!jz_token_is_punct(token, JZ_TOKEN_PUNCT_LPAREN)) {
    return false;
  }

  ++token;
  if (token->kind != JZ_TOKEN_IDENT) {
    return jz_token_is_punct(token, JZ_TOKEN_PUNCT_RPAREN);
  }

  ++token;
  return jz_token_is_punct(token, JZ_TOKEN_PUNCT_COLON)
      || jz_token_is_punct(token, JZ_TOKEN_PUNCT_COMMA)
      || (jz_token_is_punct(token, JZ_TOKEN_PUNCT_RPAREN)
          && jz_token_is_punct(token + 1, JZ_TOKEN_PUNCT_FAT_ARROW));
}

static bool
jz_is_named_arg(const jz_token* token)
{
  return token->kind == JZ_TOKEN_IDENT
      && jz_token_is_punct(token + 1, JZ_TOKEN_PUNCT_COLON);
}

/* Only for rules whose first token can also start something else */
static bool
jz_can_start(const jz_token* token, jz_rule_name rule)
{
  switch (rule) {
    case JZ_RULE_DECLARATION:
      return token->kind != JZ_TOKEN_IDENT || jz_is_function(token);
    case JZ_RULE_IMPL:
      return jz_token_is_keyword(token, JZ_TOKEN_KEYWORD_STRUCT)
          && jz_token_is_keyword(jz_skip_path(token + 1),
                                 JZ_TOKEN_KEYWORD_IMPL);
    case JZ_RULE_EXTERNAL_STRUCT:
      return jz_token_is_keyword(token, JZ_TOKEN_KEYWORD_EXTERNAL)
          && jz_token_is_keyword(token + 1, JZ_TOKEN_KEYWORD_STRUCT);
    case JZ_RULE_ASSIGNMENT:
      return token->kind == JZ_TOKEN_IDENT
          && jz_is_assignment(jz_skip_path(token));
    case JZ_RULE_CLOSURE:
      return jz_is_closure(token);
    case JZ_RULE_STRUCT_LITERAL:
      return token->kind == JZ_TOKEN_IDENT
          && jz_token_is_punct(jz_skip_path(token), JZ_TOKEN_PUNCT_LBRACE);
    default:
      return true;
  }
}

/* Rules */

static jz_ast_node*
jz_parse_rule(jz_parser* parser, jz_rule_name name);

static jz_ast_node*
jz_parse_one_of(jz_parser* parser, const jz_grammar_item* choices)
{
  for (;; ++choices) {
    jz_ast_node* node = choices->rule ? jz_parse_rule(parser, choices->rule)
                                      : jz_parse_token(parser, *choices);
    if (node || parser->failed || !(choices->flags & JZ_OR)) {
      return node;
    }
  }
}

static bool
jz_ends_with_block(const jz_ast_node* node)
{
  const jz_ast_node* last = node->children.last;
  return last->kind == JZ_AST_NODE_RULE && last->rule == JZ_RULE_BLOCK;
}

/* The last choice says how often they come. Returns whether any came */
static bool
jz_parse_choices(jz_parser* parser,
                 const jz_grammar_item* choices,
                 const jz_grammar_item* last,
                 jz_ast_node* node)
{
  bool matched = false;
  while (jz_parser_add_child(parser, node, jz_parse_one_of(parser, choices))) {
    matched = true;

    bool has_more = last->flags & JZ_REPEATED;
    if (last->separator) {
      bool block_ends =
        last->flags & JZ_BLOCK_ENDS && jz_ends_with_block(node->children.last);
      has_more = jz_parser_add_child(parser, node,
                                     jz_parse_punct(parser, last->separator))
              || (block_ends && !parser->failed);
    }

    if (!has_more) {
      break;
    }
  }

  return matched;
}

/* An item that matches nothing ends the list */
static inline bool
jz_grammar_is_end(const jz_grammar_item* item)
{
  return !item->rule && !item->punct && !item->keyword && !item->token;
}

static jz_ast_node*
jz_parse_items(jz_parser* parser, jz_rule_name name)
{
  const jz_token* start = parser->current;
  jz_arena_mark mark = jz_arena_save(parser->arena);
  jz_ast_node* node = jz_ast_node_new_rule(parser, name);
  if (!node) {
    return NULL;
  }

  const jz_token* open = start;
  const jz_grammar_item* list = NULL;
  const jz_grammar_item* item = jz_grammar_lookup(name);
  for (; !jz_grammar_is_end(item); ++item) {
    const jz_grammar_item* choices = item;
    while (item->flags & JZ_OR) {
      ++item;
    }

    bool is_list = item->separator || item->flags & JZ_REPEATED;
    open = is_list && parser->current > start ? parser->current - 1 : open;
    bool matched = jz_parse_choices(parser, choices, item, node);
    if (parser->failed) {
      return NULL;
    }

    if (!matched && !is_list && !(item->flags & JZ_OPTIONAL)) {
      if (list && item->punct) {
        jz_parser_unclosed(parser, open, *list, list->separator, item->punct);
      } else if (list) {
        jz_parser_unexpected(parser);
      } else if (parser->current != start) {
        jz_parser_missing(parser, choices, name);
      } else {
        jz_arena_rewind(parser->arena, mark);
      }
      return NULL;
    }
    list = is_list ? item : NULL;
  }

  return node;
}

static jz_ast_node*
jz_parse_expected(jz_parser* parser, jz_grammar_item item, jz_rule_name rule)
{
  jz_ast_node* node = jz_parse_one_of(parser, &item);
  if (!node && !parser->failed) {
    jz_parser_missing(parser, &item, rule);
  }

  return node;
}

/* `[T]` or `[K: V]` */
static jz_ast_node*
jz_parse_bracket_type(jz_parser* parser)
{
  if (!jz_token_is_punct(parser->current, JZ_TOKEN_PUNCT_LBRACKET)) {
    return NULL;
  }

  const jz_grammar_item type = {.rule = JZ_RULE_TYPE};
  const jz_grammar_item close = {.punct = JZ_TOKEN_PUNCT_RBRACKET};
  jz_ast_node* node = jz_ast_node_new_rule(parser, JZ_RULE_ARRAY_TYPE);
  bool ok = node
         && jz_parser_add_child(
              parser, node, jz_parse_punct(parser, JZ_TOKEN_PUNCT_LBRACKET))
         && jz_parser_add_child(
              parser, node, jz_parse_expected(parser, type, JZ_RULE_TYPE));
  if (ok
      && jz_parser_add_child(parser, node,
                             jz_parse_punct(parser, JZ_TOKEN_PUNCT_COLON))) {
    node->rule = JZ_RULE_DICT_TYPE;
    ok = jz_parser_add_child(parser, node,
                             jz_parse_expected(parser, type, JZ_RULE_TYPE));
  }
  ok = ok
    && jz_parser_add_child(parser, node,
                           jz_parse_expected(parser, close, JZ_RULE_TYPE));
  return ok ? node : NULL;
}

/* `a.b: 1`, or `a` which is short for `a: a` */
static jz_ast_node*
jz_parse_field_init(jz_parser* parser)
{
  const jz_token* token = parser->current;
  if (token->kind != JZ_TOKEN_IDENT && token->kind != JZ_TOKEN_KEYWORD) {
    return NULL;
  }

  const jz_grammar_item colon = {.punct = JZ_TOKEN_PUNCT_COLON};
  const jz_grammar_item value = {.rule = JZ_RULE_EXPRESSION};
  const jz_grammar_item any_name = {
    .token = JZ_TOKEN_IDENT,
    .flags = JZ_ANY_NAME,
  };
  jz_ast_node* node = jz_ast_node_new_rule(parser, JZ_RULE_FIELD_INIT);
  jz_ast_node* path = jz_ast_node_new_rule(parser, JZ_RULE_PATH);
  bool ok =
    node && path
    && jz_parser_add_child(parser, path, jz_parse_token(parser, any_name));
  while (ok
         && jz_parser_add_child(parser, path,
                                jz_parse_rule(parser, JZ_RULE_PATH_TAIL))) {
  }
  if (!ok || parser->failed || !jz_parser_add_child(parser, node, path)) {
    return NULL;
  }

  bool is_short = token->kind == JZ_TOKEN_IDENT
               && parser->current == token + 1
               && !jz_token_is_punct(parser->current, JZ_TOKEN_PUNCT_COLON);
  if (is_short) {
    jz_ast_node* name = jz_ast_node_new_rule(parser, JZ_RULE_NAME);
    ok = name
      && jz_parser_add_child(parser, name,
                             jz_ast_node_new_token(parser, token))
      && jz_parser_add_child(parser, node, name);
  } else {
    ok = jz_parser_add_child(
           parser, node, jz_parse_expected(parser, colon, JZ_RULE_FIELD_INIT))
      && jz_parser_add_child(
           parser, node, jz_parse_expected(parser, value, JZ_RULE_FIELD_INIT));
  }

  return ok ? node : NULL;
}

/* The first item that isn't a spread shows whether this is a dictionary */
static jz_ast_node*
jz_parse_collection(jz_parser* parser)
{
  const jz_token* open = parser->current;
  if (!jz_token_is_punct(open, JZ_TOKEN_PUNCT_LBRACKET)) {
    return NULL;
  }
  if (jz_token_is_punct(open + 1, JZ_TOKEN_PUNCT_COLON)) {
    return jz_parse_items(parser, JZ_RULE_EMPTY_DICT);
  }

  const jz_grammar_item expression = {.rule = JZ_RULE_EXPRESSION};
  jz_ast_node* node = jz_ast_node_new_rule(parser, JZ_RULE_ARRAY);
  bool is_known = false;
  bool has_more =
    node
    && jz_parser_add_child(parser, node,
                           jz_parse_punct(parser, JZ_TOKEN_PUNCT_LBRACKET));
  while (has_more) {
    jz_ast_node* item = jz_parse_rule(parser, JZ_RULE_SPREAD);
    bool is_spread = item != NULL;
    if (!item && !parser->failed) {
      item = jz_parse_rule(parser, JZ_RULE_EXPRESSION);
    }
    if (!item) {
      break;
    }

    if (!is_spread) {
      bool has_colon =
        jz_token_is_punct(parser->current, JZ_TOKEN_PUNCT_COLON);
      if (!is_known && has_colon) {
        node->rule = JZ_RULE_DICT;
      }
      is_known = true;

      if (node->rule == JZ_RULE_DICT) {
        const jz_grammar_item colon = {.punct = JZ_TOKEN_PUNCT_COLON};
        jz_ast_node* pair = jz_ast_node_new_rule(parser, JZ_RULE_DICT_PAIR);
        bool ok =
          pair && jz_parser_add_child(parser, pair, item)
          && jz_parser_add_child(
            parser, pair, jz_parse_expected(parser, colon, JZ_RULE_DICT))
          && jz_parser_add_child(
            parser, pair,
            jz_parse_expected(parser, expression, JZ_RULE_DICT));
        item = ok ? pair : NULL;
      }
    }

    has_more =
      jz_parser_add_child(parser, node, item)
      && jz_parser_add_child(parser, node,
                             jz_parse_punct(parser, JZ_TOKEN_PUNCT_COMMA));
  }

  if (parser->failed) {
    return NULL;
  }
  if (!jz_parser_add_child(parser, node,
                           jz_parse_punct(parser, JZ_TOKEN_PUNCT_RBRACKET))) {
    jz_parser_unclosed(parser, open, expression, JZ_TOKEN_PUNCT_COMMA,
                       JZ_TOKEN_PUNCT_RBRACKET);
    return NULL;
  }

  return node;
}

/* Expressions */

static bool
jz_is_number(const jz_token* token)
{
  return token->kind == JZ_TOKEN_NUMBER_I32
      || token->kind == JZ_TOKEN_NUMBER_F32;
}

static bool
jz_is_negative_number(const jz_token* token)
{
  return jz_token_is_punct(token, JZ_TOKEN_PUNCT_MINUS)
      && jz_is_number(token + 1);
}

/* The minus belongs to the number, so `-1.toString()` is `"-1"` */
static jz_ast_node*
jz_parse_number(jz_parser* parser)
{
  const jz_token* token = parser->current;
  const jz_token* minus = jz_is_negative_number(token) ? token++ : NULL;
  if (!minus && token->kind == JZ_TOKEN_NUMBER_I32
      && token->i32 == INT32_MIN) {
    jz_parser_fail(parser, token, "The number doesn't fit into an int");
    return NULL;
  }

  parser->current = token + 1;
  jz_ast_node* number = jz_ast_node_new_rule(parser, JZ_RULE_LITERAL);
  if (!number
      || !jz_parser_add_child(parser, number,
                              jz_ast_node_new_token(parser, token))) {
    return NULL;
  }
  if (!minus) {
    return number;
  }

  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_UNARY);
  if (!node || !jz_parser_adopt(parser, node, number)) {
    return NULL;
  }

  node->unary.op = minus;
  node->unary.operand = number;
  return node;
}

static inline bool
jz_is_unary_operator(const jz_token* token)
{
  return jz_token_is_punct(token, JZ_TOKEN_PUNCT_BANG)
      || jz_token_is_punct(token, JZ_TOKEN_PUNCT_MINUS);
}

static int
jz_binary_precedence(const jz_token* token)
{
  if (token->kind != JZ_TOKEN_PUNCT) {
    return 0;
  }

  switch (token->punct) {
    case JZ_TOKEN_PUNCT_PIPE_PIPE:
      return 1;
    case JZ_TOKEN_PUNCT_AMP_AMP:
      return 2;
    case JZ_TOKEN_PUNCT_EQUAL_EQUAL:
    case JZ_TOKEN_PUNCT_BANG_EQUAL:
      return 3;
    case JZ_TOKEN_PUNCT_LESS:
    case JZ_TOKEN_PUNCT_GREATER:
    case JZ_TOKEN_PUNCT_LESS_EQUAL:
    case JZ_TOKEN_PUNCT_GREATER_EQUAL:
      return 4;
    case JZ_TOKEN_PUNCT_QUESTION_QUESTION:
      return 5;
    case JZ_TOKEN_PUNCT_DOT_DOT:
      return 6;
    case JZ_TOKEN_PUNCT_PLUS:
    case JZ_TOKEN_PUNCT_MINUS:
      return 7;
    case JZ_TOKEN_PUNCT_STAR:
    case JZ_TOKEN_PUNCT_SLASH:
    case JZ_TOKEN_PUNCT_PERCENT:
      return 8;
    default:
      return 0;
  }
}

static jz_ast_node*
jz_parse_primary(jz_parser* parser, bool struct_literals)
{
  static const jz_grammar_item choices[] = {
    {.rule = JZ_RULE_LITERAL, .flags = JZ_OR},
    {.rule = JZ_RULE_STRUCT_LITERAL, .flags = JZ_OR},
    {.rule = JZ_RULE_NAME, .flags = JZ_OR},
    {.rule = JZ_RULE_GROUP, .flags = JZ_OR},
    {.rule = JZ_RULE_MATCH, .flags = JZ_OR},
    {.rule = JZ_RULE_ARRAY}, /* Or a dict */
  };

  if (!struct_literals && parser->current->kind == JZ_TOKEN_IDENT) {
    return jz_parse_rule(parser, JZ_RULE_NAME);
  }

  return jz_parse_one_of(parser, choices);
}

static jz_ast_node*
jz_parse_member(jz_parser* parser, jz_ast_node* object)
{
  const jz_grammar_item any_name = {
    .token = JZ_TOKEN_IDENT,
    .flags = JZ_ANY_NAME,
  };
  jz_parser_advance(parser);
  jz_ast_node* name = jz_parse_expected(parser, any_name, JZ_RULE_PATH_TAIL);
  jz_ast_node* node =
    name ? jz_ast_node_new(parser, JZ_AST_NODE_MEMBER) : NULL;
  if (!node || !jz_parser_adopt(parser, node, object)) {
    return NULL;
  }

  node->member.object = object;
  node->member.name = name->token;
  return node;
}

static jz_ast_node*
jz_parse_index(jz_parser* parser, jz_ast_node* object)
{
  const jz_token* open = jz_parser_advance(parser);
  const jz_grammar_item expression = {.rule = JZ_RULE_EXPRESSION};
  jz_ast_node* index =
    jz_parse_expected(parser, expression, JZ_RULE_EXPRESSION);
  jz_ast_node* node =
    index ? jz_ast_node_new(parser, JZ_AST_NODE_INDEX) : NULL;
  if (!node || !jz_parser_adopt(parser, node, object)
      || !jz_parser_adopt(parser, node, index)) {
    return NULL;
  }

  if (!jz_token_is_punct(parser->current, JZ_TOKEN_PUNCT_RBRACKET)) {
    if (parser->current->kind == JZ_TOKEN_EOF) {
      jz_parser_unclosed(parser, open, expression, 0, JZ_TOKEN_PUNCT_RBRACKET);
    }
    jz_parser_expected(parser, "`]`");
    return NULL;
  }

  jz_parser_advance(parser);
  node->index.object = object;
  node->index.index = index;
  return node;
}

/* Either all arguments have names, or none */
static jz_ast_node*
jz_parse_call(jz_parser* parser, jz_ast_node* callee)
{
  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_CALL);
  if (!node || !jz_parser_adopt(parser, node, callee)) {
    return NULL;
  }
  node->call.callee = callee;

  if (jz_token_is_punct(parser->current, JZ_TOKEN_PUNCT_COLON_COLON)) {
    node->call.type_args = jz_parse_rule(parser, JZ_RULE_TYPE_ARGS);
    if (!jz_parser_adopt(parser, node, node->call.type_args)) {
      return NULL;
    }
  }

  const jz_token* open = parser->current;
  if (!jz_token_is_punct(open, JZ_TOKEN_PUNCT_LPAREN)) {
    jz_parser_expected(parser, "`(`");
    return NULL;
  }
  jz_parser_advance(parser);

  bool is_named = jz_is_named_arg(parser->current);
  const jz_grammar_item item = {
    .rule = is_named ? JZ_RULE_NAMED_ARG : JZ_RULE_EXPRESSION,
  };
  bool has_more = true;
  while (has_more) {
    const jz_token* token = parser->current;
    if (jz_is_named_arg(token) != is_named
        && !jz_token_is_punct(token, JZ_TOKEN_PUNCT_RPAREN)) {
      jz_parser_fail(parser, token, "Either all arguments have names, or none");
      return NULL;
    }
    has_more = jz_parser_add(parser, node, &node->call.args,
                             jz_parse_rule(parser, item.rule))
            && jz_token_is_punct(parser->current, JZ_TOKEN_PUNCT_COMMA);
    if (has_more) {
      jz_parser_advance(parser);
    }
  }

  if (!parser->failed
      && !jz_token_is_punct(parser->current, JZ_TOKEN_PUNCT_RPAREN)) {
    jz_parser_unclosed(parser, open, item, JZ_TOKEN_PUNCT_COMMA,
                       JZ_TOKEN_PUNCT_RPAREN);
  }
  if (parser->failed) {
    return NULL;
  }

  jz_parser_advance(parser);
  return node;
}

static jz_ast_node*
jz_parse_suffix(jz_parser* parser, jz_ast_node* operand)
{
  const jz_token* token = parser->current;
  if (token->kind != JZ_TOKEN_PUNCT) {
    return NULL;
  }

  switch (token->punct) {
    case JZ_TOKEN_PUNCT_DOT:
      return jz_parse_member(parser, operand);
    case JZ_TOKEN_PUNCT_LBRACKET:
      return jz_parse_index(parser, operand);
    case JZ_TOKEN_PUNCT_LPAREN:
    case JZ_TOKEN_PUNCT_COLON_COLON:
      return jz_parse_call(parser, operand);
    default:
      return NULL;
  }
}

static jz_ast_node*
jz_parse_postfix(jz_parser* parser, bool struct_literals)
{
  jz_ast_node* operand = jz_parse_primary(parser, struct_literals);
  jz_ast_node* node = operand;
  while (node) {
    operand = node;
    node = jz_parse_suffix(parser, operand);
  }

  return parser->failed ? NULL : operand;
}

static jz_ast_node*
jz_parse_unary(jz_parser* parser, bool struct_literals)
{
  const jz_token* op = parser->current;
  if (!jz_is_unary_operator(op) || jz_is_negative_number(op)) {
    return jz_parse_postfix(parser, struct_literals);
  }

  jz_parser_advance(parser);
  ++parser->depth;
  jz_parser_check_depth(parser, 0);
  jz_ast_node* operand =
    parser->failed ? NULL : jz_parse_unary(parser, struct_literals);
  --parser->depth;
  if (!operand) {
    jz_parser_expected(parser, "an expression");
    return NULL;
  }

  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_UNARY);
  if (!node || !jz_parser_adopt(parser, node, operand)) {
    return NULL;
  }

  node->unary.op = op;
  node->unary.operand = operand;
  return node;
}

static jz_ast_node*
jz_parse_binary(jz_parser* parser, int min_precedence, bool struct_literals)
{
  jz_ast_node* lhs = jz_parse_unary(parser, struct_literals);
  while (lhs) {
    int precedence = jz_binary_precedence(parser->current);
    if (precedence == 0 || precedence < min_precedence) {
      return lhs;
    }

    const jz_token* op = jz_parser_advance(parser);
    jz_ast_node* rhs =
      jz_parse_binary(parser, precedence + 1, struct_literals);
    if (!rhs) {
      jz_parser_expected(parser, "an expression");
      return NULL;
    }

    jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_BINARY);
    if (!node || !jz_parser_adopt(parser, node, lhs)
        || !jz_parser_adopt(parser, node, rhs)) {
      return NULL;
    }

    node->binary.op = op;
    node->binary.lhs = lhs;
    node->binary.rhs = rhs;
    lhs = node;
  }

  return NULL;
}

static jz_ast_node*
jz_parse_by_name(jz_parser* parser, jz_rule_name name)
{
  switch (name) {
    case JZ_RULE_EXPRESSION:
      return jz_can_start(parser->current, JZ_RULE_CLOSURE)
             ? jz_parse_rule(parser, JZ_RULE_CLOSURE)
             : jz_parse_binary(parser, 1, true);
    case JZ_RULE_HEAD_EXPRESSION:
      return jz_parse_binary(parser, 1, false);
    case JZ_RULE_LITERAL:
      return jz_is_number(parser->current)
              || jz_is_negative_number(parser->current)
             ? jz_parse_number(parser)
             : jz_parse_items(parser, name);
    case JZ_RULE_ARRAY:
      return jz_parse_collection(parser);
    case JZ_RULE_ARRAY_TYPE:
      return jz_parse_bracket_type(parser);
    case JZ_RULE_FIELD_INIT:
      return jz_parse_field_init(parser);
    default:
      return jz_parse_items(parser, name);
  }
}

static jz_ast_node*
jz_parse_rule(jz_parser* parser, jz_rule_name name)
{
  if (!jz_can_start(parser->current, name)) {
    return NULL;
  }

  /* These two have no node of their own */
  bool is_nested =
    name != JZ_RULE_EXPRESSION && name != JZ_RULE_HEAD_EXPRESSION;
  parser->depth += is_nested;
  jz_parser_check_depth(parser, 0);
  jz_ast_node* node = parser->failed ? NULL : jz_parse_by_name(parser, name);
  parser->depth -= is_nested;
  return parser->failed ? NULL : node;
}

jz_ast_node*
jz_parse(jz_arena* arena,
         const jz_token_array* tokens,
         jz_syntax_error* error)
{
  if (tokens->count == 0) {
    return NULL;
  }

  jz_parser parser = {
    .arena = arena,
    .first = tokens->items,
    .current = tokens->items,
    .error = error,
  };
  return jz_parse_rule(&parser, JZ_RULE_PROGRAM);
}
