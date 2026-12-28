#include "jz_parser.h"

static const jz_grammar_rule jz_grammar[] = {

  [JZ_RULE_PROGRAM] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PACKAGE,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_DECLARATION,
          JZ_RULE_STATEMENT,
          JZ_RULE_NULL,
        },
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

  [JZ_RULE_PACKAGE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_PACKAGE,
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
          .punct = JZ_TOKEN_PUNCT_SEMICOLON,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_DECLARATION] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_IMPORT,
          JZ_RULE_EXPORT,
          JZ_RULE_STRUCT,
          JZ_RULE_IMPL,
          JZ_RULE_ENUM,
          JZ_RULE_TRAIT,
          JZ_RULE_EXTERNAL_STRUCT,
          JZ_RULE_EXTERNAL_FUNCTION,
          JZ_RULE_FUNCTION,
          JZ_RULE_NULL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_IMPORT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_IMPORT,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATH,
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

  [JZ_RULE_EXPORT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_EXPORT,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_STRUCT,
          JZ_RULE_ENUM,
          JZ_RULE_TRAIT,
          JZ_RULE_EXTERNAL_STRUCT,
          JZ_RULE_EXTERNAL_FUNCTION,
          JZ_RULE_FUNCTION,
          JZ_RULE_LET,
          JZ_RULE_NULL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_STRUCT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_STRUCT,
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
          .punct = JZ_TOKEN_PUNCT_LBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_FIELD,
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_FIELD] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_IDENT},
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE_ANNOTATION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_FIELD_DEFAULT,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_FIELD_DEFAULT] = {
    .items = (const jz_grammar_item[]){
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
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_ENUM] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_ENUM,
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
          .punct = JZ_TOKEN_PUNCT_LBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_ENUM_MEMBER,
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_ENUM_MEMBER] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_IDENT},
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_ENUM_VALUES,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_ENUM_VALUES] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PARAM,
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_TRAIT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_TRAIT,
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
          .punct = JZ_TOKEN_PUNCT_LBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TRAIT_METHOD,
        .repeat = JZ_GRAMMAR_REPEAT_0_OR_MORE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_TRAIT_METHOD] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_SIGNATURE,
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

  [JZ_RULE_IMPL] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_STRUCT,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATH,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_IMPL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATH,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_EXTERNAL_FUNCTION,
          JZ_RULE_FUNCTION,
          JZ_RULE_NULL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_0_OR_MORE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_EXTERNAL_STRUCT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_EXTERNAL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_STRUCT,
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
          .punct = JZ_TOKEN_PUNCT_SEMICOLON,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_EXTERNAL_FUNCTION] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_EXTERNAL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_SIGNATURE,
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

  [JZ_RULE_FUNCTION] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_SIGNATURE,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_BLOCK,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_SIGNATURE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_IDENT},
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE_PARAMS,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PARAM,
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_RETURN_TYPE,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_TYPE_PARAMS] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LESS,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE_PARAM,
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_GREATER,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_TYPE_PARAM] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_IDENT},
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE_BOUNDS,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_TYPE_BOUNDS] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_COLON,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATH,
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_PLUS,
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
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE_ANNOTATION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_RETURN_TYPE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_ARROW,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_PATH] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_IDENT},
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATH_TAIL,
        .repeat = JZ_GRAMMAR_REPEAT_0_OR_MORE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_PATH_TAIL] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_DOT,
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

  [JZ_RULE_TYPE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_NAMED_TYPE,
          JZ_RULE_OPTIONAL_TYPE,
          JZ_RULE_ARRAY_TYPE,
          JZ_RULE_DICT_TYPE,
          JZ_RULE_FUNCTION_TYPE,
          JZ_RULE_NULL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_TYPE_ANNOTATION] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_COLON,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_TYPE_ARGS] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LESS,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE,
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_GREATER,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_NAMED_TYPE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATH,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_OPTIONAL_TYPE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_QUESTION,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_ARRAY_TYPE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LBRACKET,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACKET,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_DICT_TYPE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LBRACKET,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE,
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
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACKET,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_FUNCTION_TYPE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE,
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_RETURN_TYPE,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_BLOCK] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_STATEMENT,
        .repeat = JZ_GRAMMAR_REPEAT_0_OR_MORE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACE,
        },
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
          JZ_RULE_ASSIGNMENT,
          JZ_RULE_RETURN,
          JZ_RULE_IF,
          JZ_RULE_MATCH_STATEMENT,
          JZ_RULE_FOR,
          JZ_RULE_WHILE,
          JZ_RULE_BREAK,
          JZ_RULE_CONTINUE,
          JZ_RULE_EXPRESSION_STATEMENT,
          JZ_RULE_NULL,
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
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_TYPE_ANNOTATION,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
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

  [JZ_RULE_ASSIGNMENT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATH,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF_TOKENS,
        .one_of_tokens = (const jz_grammar_token[]){
          {
            .token_kind = JZ_TOKEN_PUNCT,
            .punct = JZ_TOKEN_PUNCT_EQUAL,
          },
          {
            .token_kind = JZ_TOKEN_PUNCT,
            .punct = JZ_TOKEN_PUNCT_PLUS_EQUAL,
          },
          {
            .token_kind = JZ_TOKEN_PUNCT,
            .punct = JZ_TOKEN_PUNCT_MINUS_EQUAL,
          },
          {
            .token_kind = JZ_TOKEN_PUNCT,
            .punct = JZ_TOKEN_PUNCT_STAR_EQUAL,
          },
          {
            .token_kind = JZ_TOKEN_PUNCT,
            .punct = JZ_TOKEN_PUNCT_SLASH_EQUAL,
          },
          {
            .token_kind = JZ_TOKEN_PUNCT,
            .punct = JZ_TOKEN_PUNCT_PERCENT_EQUAL,
          },
          {JZ_TOKEN_INVALID},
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

  [JZ_RULE_RETURN] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_RETURN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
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

  [JZ_RULE_IF] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_IF,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_HEAD_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_BLOCK,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_ELSE,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_ELSE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_ELSE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_IF,
          JZ_RULE_BLOCK,
          JZ_RULE_NULL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_MATCH_STATEMENT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_MATCH,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_HEAD_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_BLOCK_ARM,
        .repeat = JZ_GRAMMAR_REPEAT_0_OR_MORE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_BLOCK_ARM] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATTERN,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_FAT_ARROW,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_BLOCK,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_FOR] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_FOR,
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
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_IN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_HEAD_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_BLOCK,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_WHILE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_WHILE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_HEAD_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_BLOCK,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_BREAK] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_BREAK,
        },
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

  [JZ_RULE_CONTINUE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_CONTINUE,
        },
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

  [JZ_RULE_EXPRESSION] = {
    .rule_kind = JZ_GRAMMAR_RULE_CALLBACK,
    .callback = jz_parse_expression,
  },

  [JZ_RULE_HEAD_EXPRESSION] = {
    .rule_kind = JZ_GRAMMAR_RULE_CALLBACK,
    .callback = jz_parse_head_expression,
  },

  [JZ_RULE_CLOSURE] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PARAM,
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_FAT_ARROW,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_BLOCK,
          JZ_RULE_EXPRESSION,
          JZ_RULE_NULL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_MATCH] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_KEYWORD,
          .keyword = JZ_TOKEN_KEYWORD_MATCH,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_HEAD_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_VALUE_ARM,
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_VALUE_ARM] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATTERN,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_FAT_ARROW,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_PATTERN] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF_TOKENS,
        .one_of_tokens = (const jz_grammar_token[]){
          {JZ_TOKEN_IDENT},
          {
            .token_kind = JZ_TOKEN_KEYWORD,
            .keyword = JZ_TOKEN_KEYWORD_NULL,
          },
          {
            .token_kind = JZ_TOKEN_KEYWORD,
            .keyword = JZ_TOKEN_KEYWORD_ELSE,
          },
          {JZ_TOKEN_INVALID},
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATTERN_VALUES,
        .repeat = JZ_GRAMMAR_REPEAT_OPTIONAL,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_PATTERN_VALUES] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_IDENT},
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_NAMED_ARG] = {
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
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_LITERAL] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF_TOKENS,
        .one_of_tokens = (const jz_grammar_token[]){
          {JZ_TOKEN_NUMBER_I32},
          {JZ_TOKEN_NUMBER_F32},
          {JZ_TOKEN_STRING},
          {
            .token_kind = JZ_TOKEN_KEYWORD,
            .keyword = JZ_TOKEN_KEYWORD_TRUE,
          },
          {
            .token_kind = JZ_TOKEN_KEYWORD,
            .keyword = JZ_TOKEN_KEYWORD_FALSE,
          },
          {
            .token_kind = JZ_TOKEN_KEYWORD,
            .keyword = JZ_TOKEN_KEYWORD_NULL,
          },
          {JZ_TOKEN_INVALID},
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_NAME] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {JZ_TOKEN_IDENT},
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_GROUP] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LPAREN,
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
          .punct = JZ_TOKEN_PUNCT_RPAREN,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_STRUCT_LITERAL] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATH,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_SPREAD,
          JZ_RULE_FIELD_INIT,
          JZ_RULE_NULL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACE,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_FIELD_INIT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_PATH,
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
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_SPREAD] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_DOT_DOT,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_EXPRESSION,
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_ARRAY] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LBRACKET,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_SPREAD,
          JZ_RULE_EXPRESSION,
          JZ_RULE_NULL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACKET,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_EMPTY_DICT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LBRACKET,
        },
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
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACKET,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_DICT] = {
    .items = (const jz_grammar_item[]){
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_LBRACKET,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_ONE_OF,
        .one_of = (const jz_rule_name[]){
          JZ_RULE_SPREAD,
          JZ_RULE_DICT_PAIR,
          JZ_RULE_NULL,
        },
        .repeat = JZ_GRAMMAR_REPEAT_SEPARATED,
        .separator = JZ_TOKEN_PUNCT_COMMA,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_TOKEN,
        .token = {
          .token_kind = JZ_TOKEN_PUNCT,
          .punct = JZ_TOKEN_PUNCT_RBRACKET,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {JZ_GRAMMAR_ITEM_NULL},
    },
  },

  [JZ_RULE_DICT_PAIR] = {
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
          .punct = JZ_TOKEN_PUNCT_COLON,
        },
        .repeat = JZ_GRAMMAR_REPEAT_ONCE,
      },
      {
        .item_kind = JZ_GRAMMAR_ITEM_RULE,
        .rule = JZ_RULE_EXPRESSION,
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

static const char* const jz_rule_spellings[] = {
  [JZ_RULE_NULL] = NULL,
  [JZ_RULE_PROGRAM] = "program",
  [JZ_RULE_PACKAGE] = "package",
  [JZ_RULE_DECLARATION] = "declaration",
  [JZ_RULE_IMPORT] = "import",
  [JZ_RULE_EXPORT] = "export",
  [JZ_RULE_STRUCT] = "struct",
  [JZ_RULE_FIELD] = "field",
  [JZ_RULE_FIELD_DEFAULT] = "field_default",
  [JZ_RULE_ENUM] = "enum",
  [JZ_RULE_ENUM_MEMBER] = "enum_member",
  [JZ_RULE_ENUM_VALUES] = "enum_values",
  [JZ_RULE_TRAIT] = "trait",
  [JZ_RULE_TRAIT_METHOD] = "trait_method",
  [JZ_RULE_IMPL] = "impl",
  [JZ_RULE_EXTERNAL_STRUCT] = "external_struct",
  [JZ_RULE_EXTERNAL_FUNCTION] = "external_function",
  [JZ_RULE_FUNCTION] = "function",
  [JZ_RULE_SIGNATURE] = "signature",
  [JZ_RULE_TYPE_PARAMS] = "type_params",
  [JZ_RULE_TYPE_PARAM] = "type_param",
  [JZ_RULE_TYPE_BOUNDS] = "type_bounds",
  [JZ_RULE_PARAM] = "param",
  [JZ_RULE_RETURN_TYPE] = "return_type",
  [JZ_RULE_PATH] = "path",
  [JZ_RULE_PATH_TAIL] = "path_tail",
  [JZ_RULE_TYPE] = "type",
  [JZ_RULE_TYPE_ANNOTATION] = "type_annotation",
  [JZ_RULE_TYPE_ARGS] = "type_args",
  [JZ_RULE_NAMED_TYPE] = "named_type",
  [JZ_RULE_OPTIONAL_TYPE] = "optional_type",
  [JZ_RULE_ARRAY_TYPE] = "array_type",
  [JZ_RULE_DICT_TYPE] = "dict_type",
  [JZ_RULE_FUNCTION_TYPE] = "function_type",
  [JZ_RULE_BLOCK] = "block",
  [JZ_RULE_STATEMENT] = "statement",
  [JZ_RULE_LET] = "let",
  [JZ_RULE_ASSIGNMENT] = "assignment",
  [JZ_RULE_RETURN] = "return",
  [JZ_RULE_IF] = "if",
  [JZ_RULE_ELSE] = "else",
  [JZ_RULE_MATCH_STATEMENT] = "match_statement",
  [JZ_RULE_BLOCK_ARM] = "block_arm",
  [JZ_RULE_FOR] = "for",
  [JZ_RULE_WHILE] = "while",
  [JZ_RULE_BREAK] = "break",
  [JZ_RULE_CONTINUE] = "continue",
  [JZ_RULE_EXPRESSION_STATEMENT] = "expression_statement",
  [JZ_RULE_EXPRESSION] = "expression",
  [JZ_RULE_HEAD_EXPRESSION] = "head_expression",
  [JZ_RULE_CLOSURE] = "closure",
  [JZ_RULE_MATCH] = "match",
  [JZ_RULE_VALUE_ARM] = "value_arm",
  [JZ_RULE_PATTERN] = "pattern",
  [JZ_RULE_PATTERN_VALUES] = "pattern_values",
  [JZ_RULE_NAMED_ARG] = "named_arg",
  [JZ_RULE_LITERAL] = "literal",
  [JZ_RULE_NAME] = "name",
  [JZ_RULE_GROUP] = "group",
  [JZ_RULE_STRUCT_LITERAL] = "struct_literal",
  [JZ_RULE_FIELD_INIT] = "field_init",
  [JZ_RULE_SPREAD] = "spread",
  [JZ_RULE_ARRAY] = "array",
  [JZ_RULE_EMPTY_DICT] = "empty_dict",
  [JZ_RULE_DICT] = "dict",
  [JZ_RULE_DICT_PAIR] = "dict_pair",
};

const char*
jz_rule_spelling(jz_rule_name name)
{
  return jz_rule_spellings[name];
}
