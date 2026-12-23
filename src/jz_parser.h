#pragma once

#include "jz_token.h"

typedef enum
{
  JZ_NT_INVALID,
  JZ_NT_PROGRAM,
  JZ_NT_PROGRAM_ITEMS,
  JZ_NT_STATEMENT,
  JZ_NT_EXPRESSION,
  JZ_NT_STRUCT,
  JZ_NT_LET,
  JZ_NT_BINARY,
  JZ_NT_UNARY,
} jz_nonterm;

typedef enum
{
  JZ_AST_NODE_TOKEN,
  JZ_AST_NODE_RULE,
} jz_ast_node_type;

struct jz_grammar_rule;

typedef struct
{
  jz_ast_node_type type;
  union
  {
    jz_token* token;
    struct jz_grammar_rule* rule;
  };
} jz_ast_node;

struct {
} jz_grammar_rule;

