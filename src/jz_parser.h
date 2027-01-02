#pragma once

#include "jz_arena.h"
#include "jz_token.h"

typedef enum
{
  JZ_RULE_NULL,
  JZ_RULE_PROGRAM,
  JZ_RULE_PACKAGE,
  JZ_RULE_DECLARATION,
  JZ_RULE_IMPORT,
  JZ_RULE_IMPORT_NAME,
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
  JZ_RULE_TYPE_LIST,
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
  JZ_RULE_FOR,
  JZ_RULE_FOR_ITEM,
  JZ_RULE_WHILE,
  JZ_RULE_BREAK,
  JZ_RULE_CONTINUE,
  JZ_RULE_EXPRESSION_STATEMENT,
  JZ_RULE_EXPRESSION,
  JZ_RULE_HEAD_EXPRESSION,
  JZ_RULE_CLOSURE,
  JZ_RULE_MATCH,
  JZ_RULE_ARM,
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

typedef struct jz_ast_node jz_ast_node;

typedef struct
{
  jz_ast_node* first;
  jz_ast_node* last;
} jz_ast_nodes;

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
  jz_ast_node* next; /* Of the same parent */
  jz_ast_node_kind kind;
  uint32_t height; /* How deep the nodes below it are nested */
  union
  {
    const jz_token* token;
    struct
    {
      jz_rule_name rule;
      jz_ast_nodes children;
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
      jz_ast_nodes args;      /* Expressions, or named_arg rules */
    } call;
  };
};

/* The nodes live in the arena and refer to the tokens */
jz_ast_node*
jz_parse(jz_arena* arena,
         const jz_token_array* tokens,
         jz_syntax_error* error);
