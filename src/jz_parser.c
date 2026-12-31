#include "jz_parser.h"

#include "jz_arena.h"
#include "jz_grammar.h"
#include "jz_log.h"
#include "jz_token.h"
#include "jz_utf8.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct
{
  jz_arena* arena;
  const jz_token* current;
  const jz_token* end;
  const jz_token* furthest;
} jz_parser;

typedef struct
{
  const jz_token* token;
  jz_arena_mark arena;
} jz_parser_mark;

static inline jz_parser_mark
jz_parser_save(const jz_parser* parser)
{
  return (jz_parser_mark){
    .token = parser->current,
    .arena = jz_arena_save(parser->arena),
  };
}

/* Discards every node created since the mark was saved */
static inline void
jz_parser_rewind(jz_parser* parser, jz_parser_mark mark)
{
  parser->current = mark.token;
  jz_arena_rewind(parser->arena, mark.arena);
}

static inline jz_ast_node*
jz_ast_node_new(jz_parser* parser, jz_ast_node_kind kind)
{
  jz_ast_node* node = jz_arena_alloc(parser->arena, sizeof(jz_ast_node));
  if (node) {
    *node = (jz_ast_node){.kind = kind};
  }

  return node;
}

static inline jz_ast_node*
jz_ast_node_new_token(jz_parser* parser, const jz_token* token)
{
  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_TOKEN);
  if (node) {
    node->token = token;
  }

  return node;
}

static inline jz_ast_node*
jz_ast_node_new_rule(jz_parser* parser, jz_rule_name rule)
{
  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_RULE);
  if (node) {
    node->rule = rule;
  }

  return node;
}

static inline jz_ast_node*
jz_ast_node_new_binary(jz_parser* parser,
                       const jz_token* op,
                       jz_ast_node* lhs,
                       jz_ast_node* rhs)
{
  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_BINARY);
  if (node) {
    node->binary.op = op;
    node->binary.lhs = lhs;
    node->binary.rhs = rhs;
  }

  return node;
}

static inline jz_ast_node*
jz_ast_node_new_unary(jz_parser* parser,
                      const jz_token* op,
                      jz_ast_node* operand)
{
  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_UNARY);
  if (node) {
    node->unary.op = op;
    node->unary.operand = operand;
  }

  return node;
}

static inline jz_ast_node*
jz_ast_node_new_member(jz_parser* parser,
                       jz_ast_node* object,
                       const jz_token* name)
{
  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_MEMBER);
  if (node) {
    node->member.object = object;
    node->member.name = name;
  }

  return node;
}

static inline jz_ast_node*
jz_ast_node_new_index(jz_parser* parser,
                      jz_ast_node* object,
                      jz_ast_node* index)
{
  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_INDEX);
  if (node) {
    node->index.object = object;
    node->index.index = index;
  }

  return node;
}

static inline jz_ast_node*
jz_ast_node_new_call(jz_parser* parser, jz_ast_node* callee)
{
  jz_ast_node* node = jz_ast_node_new(parser, JZ_AST_NODE_CALL);
  if (node) {
    node->call.callee = callee;
  }

  return node;
}

static bool
jz_ast_nodes_add(jz_ast_nodes* nodes, jz_ast_node* node)
{
  if (!node) {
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

static inline const jz_token*
jz_parser_peek(const jz_parser* parser)
{
  return parser->current < parser->end ? parser->current : NULL;
}

static inline const jz_token*
jz_parser_advance(jz_parser* parser)
{
  const jz_token* token = parser->current++;

  const jz_token* next = jz_parser_peek(parser);
  if (next && next > parser->furthest) {
    parser->furthest = next;
  }

  return token;
}

static inline bool
jz_token_matches(const jz_token* token, jz_grammar_item item)
{
  if (item.punct) {
    return token->kind == JZ_TOKEN_PUNCT && token->punct == item.punct;
  }
  if (item.keyword) {
    return token->kind == JZ_TOKEN_KEYWORD && token->keyword == item.keyword;
  }
  return token->kind == item.token;
}

static const jz_token*
jz_parser_accept(jz_parser* parser, jz_grammar_item item)
{
  const jz_token* token = jz_parser_peek(parser);
  return token && jz_token_matches(token, item) ? jz_parser_advance(parser)
                                                : NULL;
}

static inline const jz_token*
jz_parser_accept_punct(jz_parser* parser, jz_token_punct punct)
{
  return jz_parser_accept(parser, (jz_grammar_item){.punct = punct});
}

static jz_ast_node*
jz_parse_rule(jz_parser* parser, jz_rule_name name);

static jz_ast_node*
jz_parse_step(jz_parser* parser, jz_grammar_item item)
{
  if (item.rule) {
    return jz_parse_rule(parser, item.rule);
  }

  const jz_token* token = jz_parser_accept(parser, item);
  return token ? jz_ast_node_new_token(parser, token) : NULL;
}

static jz_ast_node*
jz_parse_one_of(jz_parser* parser, const jz_grammar_item* choices)
{
  jz_ast_node* node;
  while (!(node = jz_parse_step(parser, *choices)) && choices->flags & JZ_OR) {
    ++choices;
  }

  return node;
}

/* The last choice says how often they come */
static bool
jz_parse_choices(jz_parser* parser,
                 const jz_grammar_item* choices,
                 const jz_grammar_item* last,
                 jz_ast_nodes* nodes)
{
  const jz_grammar_item separator = {.punct = last->separator};
  bool matched = false;
  while (jz_ast_nodes_add(nodes, jz_parse_one_of(parser, choices))) {
    matched = true;
    bool has_more = last->flags & JZ_REPEATED;
    if (separator.punct) {
      has_more = jz_ast_nodes_add(nodes, jz_parse_step(parser, separator));
    }
    if (!has_more) {
      break;
    }
  }

  return matched || separator.punct || last->flags & JZ_OPTIONAL;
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
  jz_ast_node* node = jz_ast_node_new_rule(parser, name);
  if (!node) {
    return NULL;
  }

  const jz_grammar_item* item = jz_grammar_lookup(name);
  for (; !jz_grammar_is_end(item); ++item) {
    const jz_grammar_item* choices = item;
    while (item->flags & JZ_OR) {
      ++item;
    }
    if (!jz_parse_choices(parser, choices, item, &node->children)) {
      return NULL;
    }
  }

  return node;
}

static jz_ast_node*
jz_parse_expression(jz_parser* parser);

static jz_ast_node*
jz_parse_head_expression(jz_parser* parser);

static jz_ast_node*
jz_parse_rule(jz_parser* parser, jz_rule_name name)
{
  jz_parser_mark start = jz_parser_save(parser);

  jz_ast_node* node;
  switch (name) {
    case JZ_RULE_EXPRESSION:
      node = jz_parse_expression(parser);
      break;
    case JZ_RULE_HEAD_EXPRESSION:
      node = jz_parse_head_expression(parser);
      break;
    default:
      node = jz_parse_items(parser, name);
      break;
  }

  if (!node) {
    jz_parser_rewind(parser, start);
  }

  return node;
}

static inline bool
jz_is_unary_operator(const jz_token* token)
{
  if (!token || token->kind != JZ_TOKEN_PUNCT) {
    return false;
  }

  return token->punct == JZ_TOKEN_PUNCT_BANG
      || token->punct == JZ_TOKEN_PUNCT_MINUS;
}

static int
jz_binary_precedence(const jz_token* token)
{
  if (!token || token->kind != JZ_TOKEN_PUNCT) {
    return 0;
  }

  switch (token->punct) {
    case JZ_TOKEN_PUNCT_QUESTION_QUESTION:
      return 1;
    case JZ_TOKEN_PUNCT_PIPE_PIPE:
      return 2;
    case JZ_TOKEN_PUNCT_AMP_AMP:
      return 3;
    case JZ_TOKEN_PUNCT_EQUAL_EQUAL:
    case JZ_TOKEN_PUNCT_BANG_EQUAL:
      return 4;
    case JZ_TOKEN_PUNCT_LESS:
    case JZ_TOKEN_PUNCT_GREATER:
    case JZ_TOKEN_PUNCT_LESS_EQUAL:
    case JZ_TOKEN_PUNCT_GREATER_EQUAL:
      return 5;
    case JZ_TOKEN_PUNCT_PLUS:
    case JZ_TOKEN_PUNCT_MINUS:
      return 6;
    case JZ_TOKEN_PUNCT_STAR:
    case JZ_TOKEN_PUNCT_SLASH:
    case JZ_TOKEN_PUNCT_PERCENT:
      return 7;
    default:
      return 0;
  }
}

static jz_ast_node*
jz_parse_primary(jz_parser* parser, bool struct_literals)
{
  static const jz_grammar_item choices[] = {
    {.rule = JZ_RULE_LITERAL, .flags = JZ_OR},
    {.rule = JZ_RULE_NAME, .flags = JZ_OR},
    {.rule = JZ_RULE_GROUP, .flags = JZ_OR},
    {.rule = JZ_RULE_MATCH, .flags = JZ_OR},
    {.rule = JZ_RULE_ARRAY, .flags = JZ_OR},
    {.rule = JZ_RULE_EMPTY_DICT, .flags = JZ_OR},
    {.rule = JZ_RULE_DICT},
  };

  if (struct_literals) {
    jz_ast_node* node = jz_parse_rule(parser, JZ_RULE_STRUCT_LITERAL);
    if (node) {
      return node;
    }
  }

  return jz_parse_one_of(parser, choices);
}

static jz_ast_node*
jz_parse_member(jz_parser* parser, jz_ast_node* object)
{
  if (!jz_parser_accept_punct(parser, JZ_TOKEN_PUNCT_DOT)) {
    return NULL;
  }

  const jz_token* name =
    jz_parser_accept(parser, (jz_grammar_item){.token = JZ_TOKEN_IDENT});
  return name ? jz_ast_node_new_member(parser, object, name) : NULL;
}

static jz_ast_node*
jz_parse_index(jz_parser* parser, jz_ast_node* object)
{
  if (!jz_parser_accept_punct(parser, JZ_TOKEN_PUNCT_LBRACKET)) {
    return NULL;
  }

  jz_ast_node* index = jz_parse_rule(parser, JZ_RULE_EXPRESSION);
  if (!index || !jz_parser_accept_punct(parser, JZ_TOKEN_PUNCT_RBRACKET)) {
    return NULL;
  }

  return jz_ast_node_new_index(parser, object, index);
}

static bool
jz_parse_args(jz_parser* parser, jz_rule_name rule, jz_ast_nodes* args)
{
  jz_parser_mark start = jz_parser_save(parser);

  if (jz_parser_accept_punct(parser, JZ_TOKEN_PUNCT_LPAREN)) {
    while (jz_ast_nodes_add(args, jz_parse_rule(parser, rule))
           && jz_parser_accept_punct(parser, JZ_TOKEN_PUNCT_COMMA)) {
    }

    if (jz_parser_accept_punct(parser, JZ_TOKEN_PUNCT_RPAREN)) {
      return true;
    }
  }

  /* The list outlives the rewind, so it must not keep discarded nodes */
  *args = (jz_ast_nodes){0};
  jz_parser_rewind(parser, start);
  return false;
}

static jz_ast_node*
jz_parse_call(jz_parser* parser, jz_ast_node* callee)
{
  jz_ast_node* node = jz_ast_node_new_call(parser, callee);
  if (!node) {
    return NULL;
  }

  if (jz_parse_args(parser, JZ_RULE_EXPRESSION, &node->call.args)) {
    return node;
  }

  if (jz_parse_args(parser, JZ_RULE_NAMED_ARG, &node->call.args)) {
    return node;
  }

  return NULL;
}

/*
 * `name<types>(` is always a call. Anything else that starts like this is a
 * comparison.
 */
static jz_ast_node*
jz_parse_generic_call(jz_parser* parser, jz_ast_node* callee)
{
  bool is_name = callee->kind == JZ_AST_NODE_MEMBER
              || (callee->kind == JZ_AST_NODE_RULE
                  && callee->rule == JZ_RULE_NAME);
  jz_ast_node* type_args =
    is_name ? jz_parse_rule(parser, JZ_RULE_TYPE_ARGS) : NULL;
  jz_ast_node* node = type_args ? jz_parse_call(parser, callee) : NULL;
  if (node) {
    node->call.type_args = type_args;
  }

  return node;
}

/* On failure the caller rewinds the parser and keeps the operand */
static jz_ast_node*
jz_parse_suffix(jz_parser* parser, jz_ast_node* operand)
{
  const jz_token* token = jz_parser_peek(parser);
  if (!token || token->kind != JZ_TOKEN_PUNCT) {
    return NULL;
  }

  switch (token->punct) {
    case JZ_TOKEN_PUNCT_DOT:
      return jz_parse_member(parser, operand);
    case JZ_TOKEN_PUNCT_LBRACKET:
      return jz_parse_index(parser, operand);
    case JZ_TOKEN_PUNCT_LPAREN:
      return jz_parse_call(parser, operand);
    case JZ_TOKEN_PUNCT_LESS:
      return jz_parse_generic_call(parser, operand);
    default:
      return NULL;
  }
}

static jz_ast_node*
jz_parse_postfix(jz_parser* parser, bool struct_literals)
{
  jz_ast_node* operand = jz_parse_primary(parser, struct_literals);
  if (!operand) {
    return NULL;
  }

  for (;;) {
    jz_parser_mark start = jz_parser_save(parser);
    jz_ast_node* node = jz_parse_suffix(parser, operand);
    if (!node) {
      jz_parser_rewind(parser, start);
      return operand;
    }

    operand = node;
  }
}

static jz_ast_node*
jz_parse_unary(jz_parser* parser, bool struct_literals)
{
  if (!jz_is_unary_operator(jz_parser_peek(parser))) {
    return jz_parse_postfix(parser, struct_literals);
  }

  const jz_token* op = jz_parser_advance(parser);
  jz_ast_node* operand = jz_parse_unary(parser, struct_literals);
  return operand ? jz_ast_node_new_unary(parser, op, operand) : NULL;
}

static jz_ast_node*
jz_parse_binary(jz_parser* parser, int min_precedence, bool struct_literals)
{
  jz_ast_node* lhs = jz_parse_unary(parser, struct_literals);
  if (!lhs) {
    return NULL;
  }

  for (;;) {
    int precedence = jz_binary_precedence(jz_parser_peek(parser));
    if (precedence == 0 || precedence < min_precedence) {
      return lhs;
    }

    const jz_token* op = jz_parser_advance(parser);
    int next = precedence + 1;
    jz_ast_node* rhs = jz_parse_binary(parser, next, struct_literals);
    if (!rhs) {
      return NULL;
    }

    lhs = jz_ast_node_new_binary(parser, op, lhs, rhs);
    if (!lhs) {
      return NULL;
    }
  }
}

static jz_ast_node*
jz_parse_expression(jz_parser* parser)
{
  jz_ast_node* closure = jz_parse_rule(parser, JZ_RULE_CLOSURE);
  if (closure) {
    return closure;
  }

  return jz_parse_binary(parser, 1, true);
}

static jz_ast_node*
jz_parse_head_expression(jz_parser* parser)
{
  return jz_parse_binary(parser, 1, false);
}

static void
jz_parser_error(const jz_token* token, jz_syntax_error* error)
{
  char buffer[192];
  if (!error) {
    jz_log(JZ_LOG_ERR, "Unexpected token %s%s%s",
           jz_token_format(token, buffer, sizeof(buffer)),
           token->file ? " in " : "", token->file ? token->file : "");
    return;
  }

  error->line = token->line;
  error->column = token->column;
  if (token->kind == JZ_TOKEN_EOF) {
    jz_utf8_format(error->message, sizeof(error->message), "Unexpected end");
  } else {
    jz_utf8_format(error->message, sizeof(error->message),
                   "Unexpected token `%s`",
                   jz_token_spell(token, buffer, sizeof(buffer)));
  }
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
    .current = tokens->items,
    .end = tokens->items + tokens->count,
    .furthest = tokens->items,
  };

  jz_ast_node* program = jz_parse_rule(&parser, JZ_RULE_PROGRAM);
  if (!program) {
    jz_parser_error(parser.furthest, error);
  }

  return program;
}
