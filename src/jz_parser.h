#pragma once

#include "jz_arena.h"
#include "jz_list.h"
#include "jz_token.h"

typedef enum
{
  JZ_RULE_NULL,
  JZ_RULE_PROGRAM,
  JZ_RULE_PACKAGE,
  JZ_RULE_DECLARATION,
  JZ_RULE_IMPORT,
  JZ_RULE_EXPORT,
  JZ_RULE_STRUCT,
  JZ_RULE_FIELD,
  JZ_RULE_FIELD_DEFAULT,
  JZ_RULE_ENUM,
  JZ_RULE_ENUM_MEMBER,
  JZ_RULE_ENUM_VALUES,
  JZ_RULE_TRAIT,
  JZ_RULE_TRAIT_METHOD,
  JZ_RULE_IMPL,
  JZ_RULE_EXTERNAL_STRUCT,
  JZ_RULE_EXTERNAL_FUNCTION,
  JZ_RULE_FUNCTION,
  JZ_RULE_SIGNATURE,
  JZ_RULE_TYPE_PARAMS,
  JZ_RULE_TYPE_PARAM,
  JZ_RULE_TYPE_BOUNDS,
  JZ_RULE_PARAM,
  JZ_RULE_RETURN_TYPE,
  JZ_RULE_PATH,
  JZ_RULE_PATH_TAIL,
  JZ_RULE_TYPE,
  JZ_RULE_TYPE_ANNOTATION,
  JZ_RULE_TYPE_ARGS,
  JZ_RULE_NAMED_TYPE,
  JZ_RULE_OPTIONAL_TYPE,
  JZ_RULE_ARRAY_TYPE,
  JZ_RULE_DICT_TYPE,
  JZ_RULE_FUNCTION_TYPE,
  JZ_RULE_BLOCK,
  JZ_RULE_STATEMENT,
  JZ_RULE_LET,
  JZ_RULE_ASSIGNMENT,
  JZ_RULE_RETURN,
  JZ_RULE_IF,
  JZ_RULE_ELSE,
  JZ_RULE_MATCH_STATEMENT,
  JZ_RULE_BLOCK_ARM,
  JZ_RULE_FOR,
  JZ_RULE_WHILE,
  JZ_RULE_BREAK,
  JZ_RULE_CONTINUE,
  JZ_RULE_EXPRESSION_STATEMENT,
  JZ_RULE_EXPRESSION,
  JZ_RULE_HEAD_EXPRESSION,
  JZ_RULE_CLOSURE,
  JZ_RULE_MATCH,
  JZ_RULE_VALUE_ARM,
  JZ_RULE_PATTERN,
  JZ_RULE_PATTERN_VALUES,
  JZ_RULE_NAMED_ARG,
  JZ_RULE_LITERAL,
  JZ_RULE_NAME,
  JZ_RULE_GROUP,
  JZ_RULE_STRUCT_LITERAL,
  JZ_RULE_FIELD_INIT,
  JZ_RULE_SPREAD,
  JZ_RULE_ARRAY,
  JZ_RULE_EMPTY_DICT,
  JZ_RULE_DICT,
  JZ_RULE_DICT_PAIR,
} jz_rule_name;

const char*
jz_rule_spelling(jz_rule_name name);

typedef enum
{
  JZ_GRAMMAR_ITEM_NULL,
  JZ_GRAMMAR_ITEM_TOKEN,
  JZ_GRAMMAR_ITEM_RULE,
  JZ_GRAMMAR_ITEM_ONE_OF,
  JZ_GRAMMAR_ITEM_ONE_OF_TOKENS,
} jz_grammar_item_kind;

typedef enum
{
  JZ_GRAMMAR_REPEAT_NULL,
  JZ_GRAMMAR_REPEAT_ONCE,
  JZ_GRAMMAR_REPEAT_OPTIONAL,
  JZ_GRAMMAR_REPEAT_0_OR_MORE,
  JZ_GRAMMAR_REPEAT_1_OR_MORE,
  JZ_GRAMMAR_REPEAT_SEPARATED,
} jz_grammar_repeat;

typedef struct
{
  jz_token_kind token_kind;
  union
  {
    jz_token_punct punct;
    jz_token_keyword keyword;
  };
} jz_grammar_token;

typedef struct
{
  jz_grammar_item_kind item_kind;
  jz_grammar_repeat repeat;
  jz_token_punct separator;
  union
  {
    jz_grammar_token token;
    jz_rule_name rule;
    const jz_rule_name* one_of;
    const jz_grammar_token* one_of_tokens;
  };
} jz_grammar_item;

typedef struct jz_parser jz_parser;
typedef struct jz_ast_node jz_ast_node;

typedef jz_ast_node* (*jz_parse_callback)(jz_parser* parser);

typedef enum
{
  JZ_GRAMMAR_RULE_ITEMS,
  JZ_GRAMMAR_RULE_CALLBACK,
} jz_grammar_rule_kind;

typedef struct jz_grammar_rule
{
  jz_grammar_rule_kind rule_kind;
  union
  {
    const jz_grammar_item* items;
    jz_parse_callback callback;
  };
} jz_grammar_rule;

const jz_grammar_rule*
jz_grammar_lookup(jz_rule_name name);

typedef enum
{
  JZ_AST_NODE_TOKEN,
  JZ_AST_NODE_RULE,
  JZ_AST_NODE_BINARY,
  JZ_AST_NODE_UNARY,
  JZ_AST_NODE_MEMBER,
  JZ_AST_NODE_INDEX,
  JZ_AST_NODE_CALL,
} jz_ast_node_kind;

struct jz_ast_node
{
  jz_list_entry link;
  jz_ast_node_kind kind;
  union
  {
    const jz_token* token;
    struct
    {
      jz_rule_name rule;
      jz_list_head children;
    };
    struct
    {
      const jz_token* op;
      jz_ast_node* lhs;
      jz_ast_node* rhs;
    } binary;
    struct
    {
      const jz_token* op;
      jz_ast_node* operand;
    } unary;
    struct
    {
      jz_ast_node* object;
      const jz_token* name;
    } member;
    struct
    {
      jz_ast_node* object;
      jz_ast_node* index;
    } index;
    struct
    {
      jz_ast_node* callee;
      jz_ast_node* type_args; /* NULL without `<...>` */
      jz_list_head args;      /* Expressions, or named_arg rules */
    } call;
  };
};

/*
 * The nodes live in the arena and refer to the tokens. Logs what is wrong,
 * unless there is an error to fill in.
 */
jz_ast_node*
jz_parse(jz_arena* arena,
         const jz_token_array* tokens,
         jz_syntax_error* error);

jz_ast_node*
jz_parse_rule(jz_parser* parser, jz_rule_name name);

jz_ast_node*
jz_parse_expression(jz_parser* parser);

jz_ast_node*
jz_parse_head_expression(jz_parser* parser);
