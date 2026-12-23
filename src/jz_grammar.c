#include "jz_parser.h"

static const jz_grammar_rule jz_grammar[] = {

  [JZ_RULE_PROGRAM] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_STATEMENT,
        .repeat = JZ_GRAMMAR_REPEAT_0_OR_MORE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_EOF},
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_STATEMENT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_LET,
          JZ_RULE_EXPRESSION_STATEMENT,
          JZ_RULE_NULL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_EXPRESSION_STATEMENT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_SEMICOLON,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_LET] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_LET,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_IDENT},
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_EQUAL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_SEMICOLON,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_PARAM] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_IDENT},
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_COLON,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_IDENT},
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

};

const jz_grammar_rule*
jz_grammar_lookup(jz_rule_name name)
{
  return &jz_grammar[name];
}
