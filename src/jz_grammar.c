#include "jz_grammar.h"

/*
 * No rule has more than 10 steps, so an empty one follows them. The parser
 * never goes back: the first token decides which choice it takes, and
 * jz_can_start looks further ahead where that isn't enough.
 */
static const jz_grammar_item jz_grammar[][11] = {
  [JZ_RULE_PROGRAM] = {
    {.rule = JZ_RULE_PACKAGE, .flags = JZ_OPTIONAL},
    {.rule = JZ_RULE_IMPORT, .flags = JZ_OPTIONAL | JZ_REPEATED},
    {.rule = JZ_RULE_DECLARATION, .flags = JZ_OR},
    {.rule = JZ_RULE_STATEMENT, .flags = JZ_OPTIONAL | JZ_REPEATED},
    {.token = JZ_TOKEN_EOF},
  },
  [JZ_RULE_PACKAGE] = {
    {.keyword = JZ_TOKEN_KEYWORD_PACKAGE},
    {.token = JZ_TOKEN_IDENT},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_DECLARATION] = {
    {.rule = JZ_RULE_EXPORT, .flags = JZ_OR},
    {.rule = JZ_RULE_IMPL, .flags = JZ_OR},
    {.rule = JZ_RULE_STRUCT, .flags = JZ_OR},
    {.rule = JZ_RULE_ENUM, .flags = JZ_OR},
    {.rule = JZ_RULE_TRAIT, .flags = JZ_OR},
    {.rule = JZ_RULE_EXTERNAL_STRUCT, .flags = JZ_OR},
    {.rule = JZ_RULE_EXTERNAL_FUNCTION, .flags = JZ_OR},
    {.rule = JZ_RULE_FUNCTION},
  },
  [JZ_RULE_IMPORT] = {
    {.keyword = JZ_TOKEN_KEYWORD_IMPORT},
    {.rule = JZ_RULE_PATH},
    {.rule = JZ_RULE_IMPORT_NAME, .flags = JZ_OPTIONAL},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_IMPORT_NAME] = {
    {.keyword = JZ_TOKEN_KEYWORD_AS},
    {.token = JZ_TOKEN_IDENT},
  },
  [JZ_RULE_EXPORT] = {
    {.keyword = JZ_TOKEN_KEYWORD_EXPORT},
    {.rule = JZ_RULE_STRUCT, .flags = JZ_OR},
    {.rule = JZ_RULE_ENUM, .flags = JZ_OR},
    {.rule = JZ_RULE_TRAIT, .flags = JZ_OR},
    {.rule = JZ_RULE_EXTERNAL_STRUCT, .flags = JZ_OR},
    {.rule = JZ_RULE_EXTERNAL_FUNCTION, .flags = JZ_OR},
    {.rule = JZ_RULE_FUNCTION},
  },
  [JZ_RULE_STRUCT] = {
    {.keyword = JZ_TOKEN_KEYWORD_STRUCT},
    {.token = JZ_TOKEN_IDENT},
    {.punct = JZ_TOKEN_PUNCT_LBRACE},
    {.rule = JZ_RULE_FIELD, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_RBRACE},
  },
  [JZ_RULE_FIELD] = {
    {.token = JZ_TOKEN_IDENT, .flags = JZ_ANY_NAME},
    {.rule = JZ_RULE_TYPE_ANNOTATION},
    {.rule = JZ_RULE_FIELD_DEFAULT, .flags = JZ_OPTIONAL},
  },
  [JZ_RULE_FIELD_DEFAULT] = {
    {.punct = JZ_TOKEN_PUNCT_EQUAL},
    {.rule = JZ_RULE_EXPRESSION},
  },
  [JZ_RULE_ENUM] = {
    {.keyword = JZ_TOKEN_KEYWORD_ENUM},
    {.token = JZ_TOKEN_IDENT},
    {.rule = JZ_RULE_TYPE_PARAMS, .flags = JZ_OPTIONAL},
    {.punct = JZ_TOKEN_PUNCT_LBRACE},
    {.rule = JZ_RULE_ENUM_MEMBER, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_RBRACE},
  },
  [JZ_RULE_ENUM_MEMBER] = {
    {.token = JZ_TOKEN_IDENT},
    {.rule = JZ_RULE_ENUM_VALUES, .flags = JZ_OPTIONAL},
  },
  [JZ_RULE_ENUM_VALUES] = {
    {.punct = JZ_TOKEN_PUNCT_LPAREN},
    {.rule = JZ_RULE_PARAM, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_RPAREN},
  },
  [JZ_RULE_TRAIT] = {
    {.keyword = JZ_TOKEN_KEYWORD_TRAIT},
    {.token = JZ_TOKEN_IDENT},
    {.punct = JZ_TOKEN_PUNCT_LBRACE},
    {.rule = JZ_RULE_TRAIT_METHOD, .flags = JZ_OPTIONAL | JZ_REPEATED},
    {.punct = JZ_TOKEN_PUNCT_RBRACE},
  },
  [JZ_RULE_TRAIT_METHOD] = {
    {.rule = JZ_RULE_SIGNATURE},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_IMPL] = {
    {.keyword = JZ_TOKEN_KEYWORD_STRUCT},
    {.rule = JZ_RULE_PATH},
    {.keyword = JZ_TOKEN_KEYWORD_IMPL},
    {.rule = JZ_RULE_PATH, .flags = JZ_OPTIONAL},
    {.punct = JZ_TOKEN_PUNCT_LBRACE},
    {.rule = JZ_RULE_EXTERNAL_FUNCTION, .flags = JZ_OR},
    {.rule = JZ_RULE_FUNCTION, .flags = JZ_OPTIONAL | JZ_REPEATED},
    {.punct = JZ_TOKEN_PUNCT_RBRACE},
  },
  [JZ_RULE_EXTERNAL_STRUCT] = {
    {.keyword = JZ_TOKEN_KEYWORD_EXTERNAL},
    {.keyword = JZ_TOKEN_KEYWORD_STRUCT},
    {.token = JZ_TOKEN_IDENT},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_EXTERNAL_FUNCTION] = {
    {.keyword = JZ_TOKEN_KEYWORD_EXTERNAL},
    {.rule = JZ_RULE_SIGNATURE},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_FUNCTION] = {
    {.rule = JZ_RULE_SIGNATURE},
    {.rule = JZ_RULE_BLOCK},
  },
  [JZ_RULE_SIGNATURE] = {
    {.token = JZ_TOKEN_IDENT},
    {.rule = JZ_RULE_TYPE_PARAMS, .flags = JZ_OPTIONAL},
    {.punct = JZ_TOKEN_PUNCT_LPAREN},
    {.rule = JZ_RULE_PARAM, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_RPAREN},
    {.rule = JZ_RULE_RETURN_TYPE, .flags = JZ_OPTIONAL},
  },
  [JZ_RULE_TYPE_PARAMS] = {
    {.punct = JZ_TOKEN_PUNCT_LESS},
    {.rule = JZ_RULE_TYPE_PARAM, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_GREATER},
  },
  [JZ_RULE_TYPE_PARAM] = {
    {.token = JZ_TOKEN_IDENT},
    {.rule = JZ_RULE_TYPE_BOUNDS, .flags = JZ_OPTIONAL},
  },
  [JZ_RULE_TYPE_BOUNDS] = {
    {.punct = JZ_TOKEN_PUNCT_COLON},
    {.rule = JZ_RULE_PATH, .separator = JZ_TOKEN_PUNCT_PLUS},
  },
  [JZ_RULE_PARAM] = {
    {.token = JZ_TOKEN_IDENT},
    {.rule = JZ_RULE_TYPE_ANNOTATION},
  },
  [JZ_RULE_RETURN_TYPE] = {
    {.punct = JZ_TOKEN_PUNCT_ARROW},
    {.rule = JZ_RULE_TYPE},
  },
  [JZ_RULE_PATH] = {
    {.token = JZ_TOKEN_IDENT},
    {.rule = JZ_RULE_PATH_TAIL, .flags = JZ_OPTIONAL | JZ_REPEATED},
  },
  [JZ_RULE_PATH_TAIL] = {
    {.punct = JZ_TOKEN_PUNCT_DOT},
    {.token = JZ_TOKEN_IDENT, .flags = JZ_ANY_NAME},
  },
  [JZ_RULE_TYPE] = {
    {.rule = JZ_RULE_NAMED_TYPE, .flags = JZ_OR},
    {.rule = JZ_RULE_OPTIONAL_TYPE, .flags = JZ_OR},
    {.rule = JZ_RULE_ARRAY_TYPE, .flags = JZ_OR}, /* Or a dict_type */
    {.rule = JZ_RULE_FUNCTION_TYPE},
  },
  [JZ_RULE_TYPE_ANNOTATION] = {
    {.punct = JZ_TOKEN_PUNCT_COLON},
    {.rule = JZ_RULE_TYPE},
  },
  [JZ_RULE_TYPE_ARGS] = {
    {.punct = JZ_TOKEN_PUNCT_COLON_COLON},
    {.punct = JZ_TOKEN_PUNCT_LESS},
    {.rule = JZ_RULE_TYPE, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_GREATER},
  },
  [JZ_RULE_NAMED_TYPE] = {
    {.rule = JZ_RULE_PATH},
    {.rule = JZ_RULE_TYPE_LIST, .flags = JZ_OPTIONAL},
  },
  [JZ_RULE_TYPE_LIST] = {
    {.punct = JZ_TOKEN_PUNCT_LESS},
    {.rule = JZ_RULE_TYPE, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_GREATER},
  },
  [JZ_RULE_OPTIONAL_TYPE] = {
    {.punct = JZ_TOKEN_PUNCT_QUESTION},
    {.rule = JZ_RULE_TYPE},
  },
  [JZ_RULE_FUNCTION_TYPE] = {
    {.punct = JZ_TOKEN_PUNCT_LPAREN},
    {.rule = JZ_RULE_TYPE, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_RPAREN},
    {.rule = JZ_RULE_RETURN_TYPE, .flags = JZ_OPTIONAL},
  },
  [JZ_RULE_BLOCK] = {
    {.punct = JZ_TOKEN_PUNCT_LBRACE},
    {.rule = JZ_RULE_STATEMENT, .flags = JZ_OPTIONAL | JZ_REPEATED},
    {.punct = JZ_TOKEN_PUNCT_RBRACE},
  },
  [JZ_RULE_STATEMENT] = {
    {.rule = JZ_RULE_LET, .flags = JZ_OR},
    {.rule = JZ_RULE_ASSIGNMENT, .flags = JZ_OR},
    {.rule = JZ_RULE_RETURN, .flags = JZ_OR},
    {.rule = JZ_RULE_IF, .flags = JZ_OR},
    {.rule = JZ_RULE_MATCH, .flags = JZ_OR},
    {.rule = JZ_RULE_FOR, .flags = JZ_OR},
    {.rule = JZ_RULE_WHILE, .flags = JZ_OR},
    {.rule = JZ_RULE_BREAK, .flags = JZ_OR},
    {.rule = JZ_RULE_CONTINUE, .flags = JZ_OR},
    {.rule = JZ_RULE_EXPRESSION_STATEMENT},
  },
  [JZ_RULE_LET] = {
    {.keyword = JZ_TOKEN_KEYWORD_LET},
    {.token = JZ_TOKEN_IDENT},
    {.rule = JZ_RULE_TYPE_ANNOTATION, .flags = JZ_OPTIONAL},
    {.punct = JZ_TOKEN_PUNCT_EQUAL},
    {.rule = JZ_RULE_EXPRESSION},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_ASSIGNMENT] = {
    {.rule = JZ_RULE_PATH},
    {.punct = JZ_TOKEN_PUNCT_EQUAL, .flags = JZ_OR},
    {.punct = JZ_TOKEN_PUNCT_PLUS_EQUAL, .flags = JZ_OR},
    {.punct = JZ_TOKEN_PUNCT_MINUS_EQUAL, .flags = JZ_OR},
    {.punct = JZ_TOKEN_PUNCT_STAR_EQUAL, .flags = JZ_OR},
    {.punct = JZ_TOKEN_PUNCT_SLASH_EQUAL, .flags = JZ_OR},
    {.punct = JZ_TOKEN_PUNCT_PERCENT_EQUAL},
    {.rule = JZ_RULE_EXPRESSION},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_RETURN] = {
    {.keyword = JZ_TOKEN_KEYWORD_RETURN},
    {.rule = JZ_RULE_EXPRESSION, .flags = JZ_OPTIONAL},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_IF] = {
    {.keyword = JZ_TOKEN_KEYWORD_IF},
    {.rule = JZ_RULE_HEAD_EXPRESSION},
    {.rule = JZ_RULE_BLOCK},
    {.rule = JZ_RULE_ELSE, .flags = JZ_OPTIONAL},
  },
  [JZ_RULE_ELSE] = {
    {.keyword = JZ_TOKEN_KEYWORD_ELSE},
    {.rule = JZ_RULE_IF, .flags = JZ_OR},
    {.rule = JZ_RULE_BLOCK},
  },
  [JZ_RULE_FOR] = {
    {.keyword = JZ_TOKEN_KEYWORD_FOR},
    {.token = JZ_TOKEN_IDENT},
    {.rule = JZ_RULE_FOR_ITEM, .flags = JZ_OPTIONAL},
    {.keyword = JZ_TOKEN_KEYWORD_IN},
    {.rule = JZ_RULE_HEAD_EXPRESSION},
    {.rule = JZ_RULE_BLOCK},
  },
  [JZ_RULE_FOR_ITEM] = {
    {.punct = JZ_TOKEN_PUNCT_COMMA},
    {.token = JZ_TOKEN_IDENT},
  },
  [JZ_RULE_WHILE] = {
    {.keyword = JZ_TOKEN_KEYWORD_WHILE},
    {.rule = JZ_RULE_HEAD_EXPRESSION},
    {.rule = JZ_RULE_BLOCK},
  },
  [JZ_RULE_BREAK] = {
    {.keyword = JZ_TOKEN_KEYWORD_BREAK},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_CONTINUE] = {
    {.keyword = JZ_TOKEN_KEYWORD_CONTINUE},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_EXPRESSION_STATEMENT] = {
    {.rule = JZ_RULE_EXPRESSION},
    {.punct = JZ_TOKEN_PUNCT_SEMICOLON},
  },
  [JZ_RULE_CLOSURE] = {
    {.punct = JZ_TOKEN_PUNCT_LPAREN},
    {.rule = JZ_RULE_PARAM, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_RPAREN},
    {.punct = JZ_TOKEN_PUNCT_FAT_ARROW},
    {.rule = JZ_RULE_BLOCK, .flags = JZ_OR},
    {.rule = JZ_RULE_EXPRESSION},
  },
  [JZ_RULE_MATCH] = {
    {.keyword = JZ_TOKEN_KEYWORD_MATCH},
    {.rule = JZ_RULE_HEAD_EXPRESSION},
    {.punct = JZ_TOKEN_PUNCT_LBRACE},
    {
      .rule = JZ_RULE_ARM,
      .separator = JZ_TOKEN_PUNCT_COMMA,
      .flags = JZ_BLOCK_ENDS,
    },
    {.punct = JZ_TOKEN_PUNCT_RBRACE},
  },
  [JZ_RULE_ARM] = {
    {.rule = JZ_RULE_PATTERN},
    {.punct = JZ_TOKEN_PUNCT_FAT_ARROW},
    {.rule = JZ_RULE_BLOCK, .flags = JZ_OR},
    {.rule = JZ_RULE_EXPRESSION},
  },
  [JZ_RULE_PATTERN] = {
    {.token = JZ_TOKEN_IDENT, .flags = JZ_OR},
    {.rule = JZ_RULE_LITERAL}, /* Or a unary minus with one */
    {.rule = JZ_RULE_PATTERN_VALUES, .flags = JZ_OPTIONAL},
  },
  [JZ_RULE_PATTERN_VALUES] = {
    {.punct = JZ_TOKEN_PUNCT_LPAREN},
    {.token = JZ_TOKEN_IDENT, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_RPAREN},
  },
  [JZ_RULE_NAMED_ARG] = {
    {.token = JZ_TOKEN_IDENT},
    {.punct = JZ_TOKEN_PUNCT_COLON},
    {.rule = JZ_RULE_EXPRESSION},
  },
  [JZ_RULE_LITERAL] = {
    {.token = JZ_TOKEN_NUMBER_I32, .flags = JZ_OR},
    {.token = JZ_TOKEN_NUMBER_F32, .flags = JZ_OR},
    {.token = JZ_TOKEN_STRING, .flags = JZ_OR},
    {.keyword = JZ_TOKEN_KEYWORD_TRUE, .flags = JZ_OR},
    {.keyword = JZ_TOKEN_KEYWORD_FALSE, .flags = JZ_OR},
    {.keyword = JZ_TOKEN_KEYWORD_NULL},
  },
  [JZ_RULE_NAME] = {
    {.token = JZ_TOKEN_IDENT},
  },
  [JZ_RULE_GROUP] = {
    {.punct = JZ_TOKEN_PUNCT_LPAREN},
    {.rule = JZ_RULE_EXPRESSION},
    {.punct = JZ_TOKEN_PUNCT_RPAREN},
  },
  [JZ_RULE_STRUCT_LITERAL] = {
    {.rule = JZ_RULE_PATH},
    {.punct = JZ_TOKEN_PUNCT_LBRACE},
    {.rule = JZ_RULE_SPREAD, .flags = JZ_OR},
    {.rule = JZ_RULE_FIELD_INIT, .separator = JZ_TOKEN_PUNCT_COMMA},
    {.punct = JZ_TOKEN_PUNCT_RBRACE},
  },
  [JZ_RULE_SPREAD] = {
    {.punct = JZ_TOKEN_PUNCT_DOT_DOT},
    {.rule = JZ_RULE_EXPRESSION},
  },
  [JZ_RULE_EMPTY_DICT] = {
    {.punct = JZ_TOKEN_PUNCT_LBRACKET},
    {.punct = JZ_TOKEN_PUNCT_COLON},
    {.punct = JZ_TOKEN_PUNCT_RBRACKET},
  },
};

const jz_grammar_item*
jz_grammar_lookup(jz_rule_name name)
{
  return jz_grammar[name];
}

static const char* const jz_rule_spellings[] = {
  [JZ_RULE_NULL] = NULL,
  [JZ_RULE_PROGRAM] = "program",
  [JZ_RULE_PACKAGE] = "package",
  [JZ_RULE_DECLARATION] = "declaration",
  [JZ_RULE_IMPORT] = "import",
  [JZ_RULE_IMPORT_NAME] = "import_name",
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
  [JZ_RULE_TYPE_LIST] = "type_list",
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
  [JZ_RULE_FOR] = "for",
  [JZ_RULE_FOR_ITEM] = "for_item",
  [JZ_RULE_WHILE] = "while",
  [JZ_RULE_BREAK] = "break",
  [JZ_RULE_CONTINUE] = "continue",
  [JZ_RULE_EXPRESSION_STATEMENT] = "expression_statement",
  [JZ_RULE_EXPRESSION] = "expression",
  [JZ_RULE_HEAD_EXPRESSION] = "head_expression",
  [JZ_RULE_CLOSURE] = "closure",
  [JZ_RULE_MATCH] = "match",
  [JZ_RULE_ARM] = "arm",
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
