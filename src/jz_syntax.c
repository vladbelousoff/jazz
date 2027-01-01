#include "jz_syntax.h"

#include "jz_arena.h"
#include "jz_lexer.h"
#include "jz_module.h"
#include "jz_parser.h"
#include "jz_token.h"
#include "jz_utf8.h"
#include "jz_vm.h"

#include <string.h>

/*
 * The host can load another syntax.jz, so nothing here relies on its
 * declarations. Values that are only half done after a failure belong to the
 * caller, like the finished ones.
 */

static bool
jz_syntax_new_enum(jz_script* script,
                   const char* name,
                   const char* member,
                   jz_value* out)
{
  return jz_new_enum(script, jz_id_of(name), jz_id_of(member), out);
}

static bool
jz_syntax_set_int(jz_value* target, const char* field, size_t value)
{
  return jz_set_field(target, jz_id_of(field), jz_int((int32_t)value));
}

static bool
jz_syntax_set_text(jz_value* target,
                   const char* field,
                   const char* text,
                   size_t length)
{
  jz_value string;
  return jz_new_string(text, length, &string)
      && jz_set_field(target, jz_id_of(field), string);
}

static bool
jz_syntax_token_kind(jz_script* script, const jz_token* token, jz_value* out)
{
  static const char name[] = "syntax.TokenKind";
  switch (token->kind) {
    case JZ_TOKEN_IDENT:
      return jz_syntax_new_enum(script, name, "Ident", out)
          && jz_syntax_set_text(out, "name", token->ident.start,
                                token->ident.length);
    case JZ_TOKEN_KEYWORD: {
      const char* text = jz_token_keyword_spelling(token->keyword);
      return jz_syntax_new_enum(script, name, "Keyword", out)
          && jz_syntax_set_text(out, "text", text, strlen(text));
    }
    case JZ_TOKEN_NUMBER_I32:
      return jz_syntax_new_enum(script, name, "Int", out)
          && jz_set_field(out, jz_id_of("value"), jz_int(token->i32));
    case JZ_TOKEN_NUMBER_F32:
      return jz_syntax_new_enum(script, name, "Float", out)
          && jz_set_field(out, jz_id_of("value"), jz_float(token->f32));
    case JZ_TOKEN_STRING:
      return jz_syntax_new_enum(script, name, "String", out)
          && jz_syntax_set_text(out, "text", token->string,
                                strlen(token->string));
    case JZ_TOKEN_PUNCT: {
      const char* text = jz_token_punct_spelling(token->punct);
      return jz_syntax_new_enum(script, name, "Punct", out)
          && jz_syntax_set_text(out, "text", text, strlen(text));
    }
    case JZ_TOKEN_EOF:
      return jz_syntax_new_enum(script, name, "End", out);
    case JZ_TOKEN_INVALID:
    default:
      return false;
  }
}

static bool
jz_syntax_token(jz_script* script, const jz_token* token, jz_value* out)
{
  if (!jz_new_struct(script, jz_id_of("syntax.Token"), out)) {
    return false;
  }

  jz_value kind = jz_null();
  bool ok = jz_syntax_token_kind(script, token, &kind);
  return jz_set_field(out, jz_id_of("kind"), kind) && ok
      && jz_syntax_set_int(out, "line", token->line)
      && jz_syntax_set_int(out, "column", token->column);
}

static bool
jz_syntax_set_token(jz_script* script,
                    jz_value* target,
                    const char* field,
                    const jz_token* token)
{
  jz_value value = jz_null();
  bool ok = jz_syntax_token(script, token, &value);
  return jz_set_field(target, jz_id_of(field), value) && ok;
}

static bool
jz_syntax_set_tokens(jz_script* script,
                     jz_value* target,
                     const char* field,
                     const jz_token_array* tokens)
{
  jz_value array = jz_null();
  bool ok = jz_new_array(&array);
  for (size_t i = 0; i < tokens->count && ok; ++i) {
    jz_value item = jz_null();
    ok = jz_syntax_token(script, &tokens->items[i], &item);
    ok = jz_array_push(&array, item) && ok;
  }
  return jz_set_field(target, jz_id_of(field), array) && ok;
}

static bool
jz_syntax_node(jz_script* script, const jz_ast_node* node, jz_value* out);

static bool
jz_syntax_set_node(jz_script* script,
                   jz_value* target,
                   const char* field,
                   const jz_ast_node* node)
{
  jz_value value = jz_null();
  bool ok = jz_syntax_node(script, node, &value);
  return jz_set_field(target, jz_id_of(field), value) && ok;
}

static bool
jz_syntax_set_nodes(jz_script* script,
                    jz_value* target,
                    const char* field,
                    const jz_ast_nodes* nodes)
{
  jz_value array = jz_null();
  bool ok = jz_new_array(&array);
  const jz_ast_node* child = nodes->first;
  for (; child; child = child->next) {
    if (!ok) {
      break;
    }
    jz_value item = jz_null();
    ok = jz_syntax_node(script, child, &item);
    ok = jz_array_push(&array, item) && ok;
  }
  return jz_set_field(target, jz_id_of(field), array) && ok;
}

static bool
jz_syntax_node(jz_script* script, const jz_ast_node* node, jz_value* out)
{
  static const char name[] = "syntax.Node";
  switch (node->kind) {
    case JZ_AST_NODE_TOKEN:
      return jz_syntax_new_enum(script, name, "Token", out)
          && jz_syntax_set_token(script, out, "token", node->token);
    case JZ_AST_NODE_RULE: {
      const char* rule = jz_rule_spelling(node->rule);
      return jz_syntax_new_enum(script, name, "Rule", out)
          && jz_syntax_set_text(out, "name", rule, strlen(rule))
          && jz_syntax_set_nodes(script, out, "children", &node->children);
    }
    case JZ_AST_NODE_BINARY:
      return jz_syntax_new_enum(script, name, "Binary", out)
          && jz_syntax_set_token(script, out, "op", node->binary.op)
          && jz_syntax_set_node(script, out, "lhs", node->binary.lhs)
          && jz_syntax_set_node(script, out, "rhs", node->binary.rhs);
    case JZ_AST_NODE_UNARY:
      return jz_syntax_new_enum(script, name, "Unary", out)
          && jz_syntax_set_token(script, out, "op", node->unary.op)
          && jz_syntax_set_node(script, out, "operand", node->unary.operand);
    case JZ_AST_NODE_MEMBER:
      return jz_syntax_new_enum(script, name, "Member", out)
          && jz_syntax_set_node(script, out, "object", node->member.object)
          && jz_syntax_set_token(script, out, "name", node->member.name);
    case JZ_AST_NODE_INDEX:
      return jz_syntax_new_enum(script, name, "Index", out)
          && jz_syntax_set_node(script, out, "object", node->index.object)
          && jz_syntax_set_node(script, out, "index", node->index.index);
    case JZ_AST_NODE_CALL: {
      const jz_ast_node* types = node->call.type_args;
      return jz_syntax_new_enum(script, name, "Call", out)
          && jz_syntax_set_node(script, out, "callee", node->call.callee)
          && (types ? jz_syntax_set_node(script, out, "typeArgs", types)
                    : jz_set_field(out, jz_id_of("typeArgs"), jz_null()))
          && jz_syntax_set_nodes(script, out, "args", &node->call.args);
    }
    default:
      return false;
  }
}

static bool
jz_syntax_set_error(jz_script* script,
                    jz_value* target,
                    const char* field,
                    const jz_syntax_error* error)
{
  jz_value value = jz_null();
  bool ok = jz_new_struct(script, jz_id_of("syntax.Error"), &value)
         && jz_syntax_set_text(&value, "message", error->message,
                               strlen(error->message))
         && jz_syntax_set_int(&value, "line", error->line)
         && jz_syntax_set_int(&value, "column", error->column);
  return jz_set_field(target, jz_id_of(field), value) && ok;
}

enum
{
  JZ_SYNTAX_FILE = 1 << 0, /* The argument is a path, not the text */
  JZ_SYNTAX_TREE = 1 << 1, /* Parses the tokens too */
};

static bool
jz_syntax_run(jz_script* script,
              const jz_value* args,
              size_t arg_count,
              unsigned flags,
              jz_value* result)
{
  const char* text;
  if (arg_count != 1 || !jz_get_string(args[0], &text, NULL)) {
    return false;
  }

  jz_arena arena = {0};
  jz_token_array tokens = {0};
  jz_syntax_error error = {0};
  if (flags & JZ_SYNTAX_FILE) {
    const char* path = text;
    text = jz_loader_read(jz_vm_loader(script->vm), &arena, path, NULL);
    if (!text) {
      jz_utf8_format(error.message, sizeof(error.message), "Can't read %s",
                     path);
    }
  }

  const jz_ast_node* root = NULL;
  bool ok = text && jz_tokenize(&tokens, text, NULL, &error);
  if (ok && flags & JZ_SYNTAX_TREE) {
    root = jz_parse(&arena, &tokens, &error);
    ok = root != NULL;
  }

  const char* name =
    flags & JZ_SYNTAX_TREE ? "syntax.ParseResult" : "syntax.TokenizeResult";
  if (ok) {
    ok = jz_syntax_new_enum(script, name, "Ok", result)
      && (root ? jz_syntax_set_node(script, result, "root", root)
               : jz_syntax_set_tokens(script, result, "tokens", &tokens));
  } else if (error.message[0]) {
    ok = jz_syntax_new_enum(script, name, "Failed", result)
      && jz_syntax_set_error(script, result, "error", &error);
  } else {
    jz_script_error(script, "Out of memory");
  }

  jz_token_array_clear(&tokens);
  jz_arena_free(&arena);
  return ok;
}

bool
jz_syntax_tokenize(jz_script* script,
                   const jz_value* args,
                   size_t arg_count,
                   jz_value* result,
                   void* user)
{
  (void)user;
  return jz_syntax_run(script, args, arg_count, 0, result);
}

bool
jz_syntax_tokenize_file(jz_script* script,
                        const jz_value* args,
                        size_t arg_count,
                        jz_value* result,
                        void* user)
{
  (void)user;
  return jz_syntax_run(script, args, arg_count, JZ_SYNTAX_FILE, result);
}

bool
jz_syntax_parse(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)user;
  return jz_syntax_run(script, args, arg_count, JZ_SYNTAX_TREE, result);
}

bool
jz_syntax_parse_file(jz_script* script,
                     const jz_value* args,
                     size_t arg_count,
                     jz_value* result,
                     void* user)
{
  (void)user;
  return jz_syntax_run(script, args, arg_count,
                       JZ_SYNTAX_FILE | JZ_SYNTAX_TREE, result);
}
