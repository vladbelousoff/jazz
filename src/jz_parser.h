#pragma once

#include "jz_token.h"

typedef enum
{
  JZ_RULE_NULL,
  JZ_RULE_PROGRAM,
  JZ_RULE_STATEMENT,
  JZ_RULE_EXPRESSION_STATEMENT,
  JZ_RULE_EXPRESSION,
  JZ_RULE_STRUCT,
  JZ_RULE_LET,
  JZ_RULE_PARAM,
  JZ_RULE_BINARY,
  JZ_RULE_UNARY,
} jz_rule_name;

typedef enum
{
  JZ_GRAMMAR_ITEM_NULL,
  JZ_GRAMMAR_ITEM_TOKEN,
  JZ_GRAMMAR_ITEM_RULE,
  JZ_GRAMMAR_ITEM_ONE_OF,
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
  jz_grammar_item_kind item_kind;
  jz_grammar_repeat repeat;
  jz_token_punct separator;
  union
  {
    struct
    {
      jz_token_kind token_kind;
      union
      {
        jz_token_punct punct;
        jz_token_keyword keyword;
      };
    } token;
    jz_rule_name rule;
    const jz_rule_name* one_of;
  };
} jz_grammar_item;

typedef struct jz_grammar_rule
{
  const jz_grammar_item* items;
} jz_grammar_rule;

const jz_grammar_rule*
jz_grammar_lookup(jz_rule_name name);

typedef enum
{
  JZ_AST_NODE_TOKEN,
  JZ_AST_NODE_RULE,
} jz_ast_node_kind;

typedef struct
{
  jz_ast_node_kind kind;
  union
  {
    jz_token* token;
    const jz_grammar_rule* rule;
  };
} jz_ast_node;
