#include "jz_ast_json.h"

#include <yyjson.h>

#include "jz_list.h"
#include "jz_log.h"
#include "jz_token.h"
#include "jz_util.h"

/*
 * Strings are referenced rather than copied, so the document must not
 * outlive the tokens and the source text.
 */
static yyjson_mut_val*
jz_ast_json_token(yyjson_mut_doc* doc, const jz_token* token)
{
  const char* kind;
  yyjson_mut_val* value;

  switch (token->kind) {
    case JZ_TOKEN_IDENT:
      kind = "ident";
      value = yyjson_mut_strn(doc, token->ident.start, token->ident.length);
      break;
    case JZ_TOKEN_KEYWORD:
      kind = "keyword";
      value = yyjson_mut_str(doc, jz_token_keyword_spelling(token->keyword));
      break;
    case JZ_TOKEN_NUMBER_I32:
      kind = "int";
      value = yyjson_mut_sint(doc, token->i32);
      break;
    case JZ_TOKEN_NUMBER_F32:
      kind = "float";
      value = yyjson_mut_float(doc, token->f32);
      break;
    case JZ_TOKEN_PUNCT:
      kind = "punct";
      value = yyjson_mut_str(doc, jz_token_punct_spelling(token->punct));
      break;
    case JZ_TOKEN_STRING:
      kind = "string";
      value = yyjson_mut_str(doc, token->string);
      break;
    case JZ_TOKEN_EOF:
      kind = "eof";
      value = yyjson_mut_null(doc);
      break;
    case JZ_TOKEN_INVALID:
    default:
      kind = "invalid";
      value = yyjson_mut_null(doc);
      break;
  }

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "token", kind)
         && yyjson_mut_obj_add_val(doc, object, "value", value)
         && yyjson_mut_obj_add_uint(doc, object, "line", token->line)
         && yyjson_mut_obj_add_uint(doc, object, "column", token->column);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jz_ast_json_node(yyjson_mut_doc* doc, const jz_ast_node* node);

static yyjson_mut_val*
jz_ast_json_list(yyjson_mut_doc* doc, const jz_list_head* head)
{
  yyjson_mut_val* array = yyjson_mut_arr(doc);
  const jz_list_entry* entry;
  jz_list_for_each(entry, head) {
    const jz_ast_node* node = jz_container_of(entry, jz_ast_node, link);
    if (!yyjson_mut_arr_add_val(array, jz_ast_json_node(doc, node))) {
      return NULL;
    }
  }

  return array;
}

static yyjson_mut_val*
jz_ast_json_rule(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  const char* rule = jz_rule_spelling(node->rule);
  yyjson_mut_val* children = jz_ast_json_list(doc, &node->children);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", rule)
         && yyjson_mut_obj_add_val(doc, object, "children", children);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jz_ast_json_binary(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* op = jz_ast_json_token(doc, node->binary.op);
  yyjson_mut_val* lhs = jz_ast_json_node(doc, node->binary.lhs);
  yyjson_mut_val* rhs = jz_ast_json_node(doc, node->binary.rhs);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "binary")
         && yyjson_mut_obj_add_val(doc, object, "op", op)
         && yyjson_mut_obj_add_val(doc, object, "lhs", lhs)
         && yyjson_mut_obj_add_val(doc, object, "rhs", rhs);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jz_ast_json_unary(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* op = jz_ast_json_token(doc, node->unary.op);
  yyjson_mut_val* operand = jz_ast_json_node(doc, node->unary.operand);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "unary")
         && yyjson_mut_obj_add_val(doc, object, "op", op)
         && yyjson_mut_obj_add_val(doc, object, "operand", operand);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jz_ast_json_cast(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* operand = jz_ast_json_node(doc, node->cast.operand);
  yyjson_mut_val* type = jz_ast_json_node(doc, node->cast.type);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "cast")
         && yyjson_mut_obj_add_val(doc, object, "operand", operand)
         && yyjson_mut_obj_add_val(doc, object, "type", type);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jz_ast_json_member(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* target = jz_ast_json_node(doc, node->member.object);
  yyjson_mut_val* name = jz_ast_json_token(doc, node->member.name);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "member")
         && yyjson_mut_obj_add_val(doc, object, "object", target)
         && yyjson_mut_obj_add_val(doc, object, "name", name);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jz_ast_json_index(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* target = jz_ast_json_node(doc, node->index.object);
  yyjson_mut_val* index = jz_ast_json_node(doc, node->index.index);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "index")
         && yyjson_mut_obj_add_val(doc, object, "object", target)
         && yyjson_mut_obj_add_val(doc, object, "index", index);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jz_ast_json_call(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* callee = jz_ast_json_node(doc, node->call.callee);
  yyjson_mut_val* args = jz_ast_json_list(doc, &node->call.args);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "call")
         && yyjson_mut_obj_add_val(doc, object, "callee", callee)
         && yyjson_mut_obj_add_val(doc, object, "args", args);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jz_ast_json_node(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  switch (node->kind) {
    case JZ_AST_NODE_TOKEN:
      return jz_ast_json_token(doc, node->token);
    case JZ_AST_NODE_RULE:
      return jz_ast_json_rule(doc, node);
    case JZ_AST_NODE_BINARY:
      return jz_ast_json_binary(doc, node);
    case JZ_AST_NODE_UNARY:
      return jz_ast_json_unary(doc, node);
    case JZ_AST_NODE_CAST:
      return jz_ast_json_cast(doc, node);
    case JZ_AST_NODE_MEMBER:
      return jz_ast_json_member(doc, node);
    case JZ_AST_NODE_INDEX:
      return jz_ast_json_index(doc, node);
    case JZ_AST_NODE_CALL:
      return jz_ast_json_call(doc, node);
    default:
      return NULL;
  }
}

bool
jz_ast_json_write(FILE* stream, const jz_ast_node* root)
{
  yyjson_mut_doc* doc = yyjson_mut_doc_new(NULL);
  yyjson_mut_val* value = doc ? jz_ast_json_node(doc, root) : NULL;
  if (!value) {
    jz_log(JZ_LOG_ERR, "Out of memory while building AST JSON");
    yyjson_mut_doc_free(doc);
    return false;
  }

  yyjson_mut_doc_set_root(doc, value);

  const yyjson_write_flag flags = YYJSON_WRITE_PRETTY_TWO_SPACES
                                | YYJSON_WRITE_NEWLINE_AT_END;
  yyjson_write_err error;
  bool ok = yyjson_mut_write_fp(stream, doc, flags, NULL, &error);
  if (!ok) {
    jz_log(JZ_LOG_ERR, "Failed to write AST JSON: %s", error.msg);
  }

  yyjson_mut_doc_free(doc);
  return ok;
}
