#include "jz_check.h"

#include "jz_list.h"
#include "jz_log.h"
#include "jz_token.h"
#include "jz_utf8.h"
#include "jz_util.h"

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define JZ_MAX_FIELDS    256
#define JZ_TYPE_TEXT_MAX 128

typedef struct jz_method
{
  const char* name;
  jz_hir_function* function;
  const jz_ast_node* impl;
  struct jz_method* next;
} jz_method;

typedef struct jz_struct_decl
{
  jz_struct_info* info;
  const jz_type* type;
  const jz_ast_node* node;
  const jz_ast_node** defaults;
  jz_hir_function** default_functions; /* NULL for literals */
  jz_method* methods;
  struct jz_struct_decl* next;
} jz_struct_decl;

typedef struct jz_enum_decl
{
  jz_enum_info* info;
  const jz_type* type;
  struct jz_enum_decl* next;
} jz_enum_decl;

typedef struct jz_trait_decl
{
  const char* name;
  const jz_ast_node* node;
  struct jz_trait_decl* next;
} jz_trait_decl;

typedef struct jz_pending_body
{
  jz_hir_function* function;
  const jz_ast_node* body;
  const jz_type* self;
  bool is_default;
  struct jz_pending_body* next;
} jz_pending_body;

typedef struct jz_binding
{
  jz_local* local;
  struct jz_binding* next;
} jz_binding;

typedef struct jz_capture
{
  jz_local* source; /* In the function around the closure */
  jz_local* local;
  struct jz_capture* next;
} jz_capture;

/* A closure whose body is being checked */
typedef struct
{
  jz_capture* captures;
  jz_capture** last_capture;
  size_t capture_count;
  const jz_type* result; /* NULL until something is returned */
  const jz_token* result_token;
} jz_closure;

typedef struct jz_scope
{
  jz_binding* bindings;
  struct jz_scope* parent;
  jz_closure* closure; /* Set when the parent is outside of this closure */
} jz_scope;

typedef struct jz_global_read
{
  jz_expr* expr;
  struct jz_global_read* next;
} jz_global_read;

/* What the value of an assignment to a global does */
typedef struct
{
  const jz_global* global;
  jz_global_read* reads; /* Of that global */
  bool calls_script;     /* Functions that can use the global themselves */
} jz_global_assignment;

typedef struct
{
  jz_arena* arena;
  jz_program* program;
  jz_type_table* types;
  jmp_buf out_of_memory;
  size_t error_count;

  jz_struct_decl* structs;
  jz_enum_decl* enums;
  jz_trait_decl* traits;
  jz_global* globals;
  size_t global_count;
  jz_hir_function* functions;
  size_t function_count;
  const jz_hir_function* to_json;
  const jz_hir_function* to_string;
  jz_pending_body* bodies;
  jz_pending_body** last_body;
  jz_struct_decl** last_struct;

  const jz_type* self;
  const jz_type* result;
  jz_closure* closure;              /* NULL outside of closures */
  jz_scope* scope;                  /* NULL where let declares globals */
  jz_global_assignment* assignment; /* NULL outside of its value */
  int loop_depth;
  bool allows_any;
} jz_checker;

static void*
jz_check_require(jz_checker* checker, const void* ptr)
{
  if (!ptr) {
    longjmp(checker->out_of_memory, 1);
  }

  return (void*)ptr;
}

static void*
jz_check_alloc_in(jz_checker* checker,
                  jz_arena* arena,
                  size_t count,
                  size_t size)
{
  if (count > SIZE_MAX / size) {
    jz_check_require(checker, NULL);
  }

  size_t total = count > 0 ? count * size : size;
  void* ptr = jz_check_require(checker, jz_arena_alloc(arena, total));
  memset(ptr, 0, total);
  return ptr;
}

#define jz_check_new(checker, type, count)                                       \
  ((type*)jz_check_alloc_in((checker), (checker)->arena, (count), sizeof(type)))

#define jz_check_new_static(checker, type, count)                  \
  ((type*)jz_check_alloc_in((checker), &(checker)->program->arena, \
                            (count), sizeof(type)))

static const char*
jz_check_name(jz_checker* checker, const jz_token* token)
{
  char* name = jz_check_new_static(checker, char, token->ident.length + 1);
  memcpy(name, token->ident.start, token->ident.length);
  return name;
}

static const char*
jz_check_join_name(jz_checker* checker, const char* owner, const char* name)
{
  size_t size = strlen(owner) + strlen(name) + 2;
  char* joined = jz_check_new_static(checker, char, size);
  snprintf(joined, size, "%s.%s", owner, name);
  return joined;
}

static const jz_token*
jz_node_token(const jz_ast_node* node)
{
  for (;;) {
    switch (node->kind) {
      case JZ_AST_NODE_TOKEN:
        return node->token;
      case JZ_AST_NODE_RULE:
        node = jz_container_of(node->children.next, jz_ast_node, link);
        break;
      case JZ_AST_NODE_BINARY:
        return node->binary.op;
      case JZ_AST_NODE_UNARY:
        return node->unary.op;
      case JZ_AST_NODE_CAST:
        node = node->cast.operand;
        break;
      case JZ_AST_NODE_MEMBER:
        return node->member.name;
      case JZ_AST_NODE_INDEX:
        node = node->index.object;
        break;
      case JZ_AST_NODE_CALL:
        node = node->call.callee;
        break;
    }
  }
}

static void
jz_check_error(jz_checker* checker, const jz_token* token, const char* fmt, ...)
{
  char message[512];
  va_list ap;
  va_start(ap, fmt);
  jz_utf8_format_args(message, sizeof(message), fmt, ap);
  va_end(ap);

  char location[JZ_LOCATION_MAX];
  jz_log(JZ_LOG_ERR, "Error at %s: %s",
         jz_token_location(token, location, sizeof(location)), message);
  ++checker->error_count;
}

static bool
jz_check_assignable(jz_checker* checker,
                    const jz_token* token,
                    const jz_type* from,
                    const jz_type* to,
                    const char* what)
{
  if (jz_type_assignable(from, to)) {
    return true;
  }

  char expected[JZ_TYPE_TEXT_MAX];
  char actual[JZ_TYPE_TEXT_MAX];
  jz_type_format(to, expected, sizeof(expected));
  jz_type_format(from, actual, sizeof(actual));
  jz_check_error(checker, token, "%s must be %s, not %s",
                 what, expected, actual);
  return false;
}

static inline jz_ast_node*
jz_node_of(jz_list_entry* entry)
{
  return jz_container_of(entry, jz_ast_node, link);
}

static inline bool
jz_node_is(const jz_ast_node* node, jz_rule_name rule)
{
  return node->kind == JZ_AST_NODE_RULE && node->rule == rule;
}

static inline bool
jz_node_is_ident(const jz_ast_node* node)
{
  return node->kind == JZ_AST_NODE_TOKEN && node->token->kind == JZ_TOKEN_IDENT;
}

static const jz_ast_node*
jz_node_child(const jz_ast_node* node, jz_rule_name rule)
{
  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    if (jz_node_is(jz_node_of(entry), rule)) {
      return jz_node_of(entry);
    }
  }

  return NULL;
}

static size_t
jz_node_count(const jz_ast_node* node, jz_rule_name rule)
{
  size_t count = 0;
  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    count += jz_node_is(jz_node_of(entry), rule);
  }

  return count;
}

static const jz_token*
jz_node_ident(const jz_ast_node* node)
{
  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    if (jz_node_is_ident(jz_node_of(entry))) {
      return jz_node_of(entry)->token;
    }
  }

  return NULL;
}

/* The last child that is not a token, which is where rules keep expressions */
static const jz_ast_node*
jz_node_expression(const jz_ast_node* node)
{
  const jz_ast_node* found = NULL;
  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    if (jz_node_of(entry)->kind != JZ_AST_NODE_TOKEN) {
      found = jz_node_of(entry);
    }
  }

  return found;
}

static inline const jz_ast_node*
jz_node_first(const jz_ast_node* node)
{
  return jz_node_of(node->children.next);
}

static bool
jz_ident_is(const jz_token* token, const char* name)
{
  size_t length = token->ident.length;
  return strncmp(token->ident.start, name, length) == 0 && name[length] == 0;
}

#define jz_ident_args(token) (int)(token)->ident.length, (token)->ident.start

static jz_struct_decl*
jz_find_struct(const jz_checker* checker, const jz_token* name)
{
  jz_struct_decl* decl = checker->structs;
  while (decl && !jz_ident_is(name, decl->info->name)) {
    decl = decl->next;
  }

  return decl;
}

static jz_struct_decl*
jz_struct_of(const jz_checker* checker, const jz_type* type)
{
  jz_struct_decl* decl = checker->structs;
  while (decl && decl->type != type) {
    decl = decl->next;
  }

  return decl;
}

static jz_enum_decl*
jz_find_enum(const jz_checker* checker, const jz_token* name)
{
  jz_enum_decl* decl = checker->enums;
  while (decl && !jz_ident_is(name, decl->info->name)) {
    decl = decl->next;
  }

  return decl;
}

static jz_trait_decl*
jz_find_trait(const jz_checker* checker, const jz_token* name)
{
  jz_trait_decl* decl = checker->traits;
  while (decl && !jz_ident_is(name, decl->name)) {
    decl = decl->next;
  }

  return decl;
}

static jz_global*
jz_find_global(const jz_checker* checker, const jz_token* name)
{
  jz_global* global = checker->globals;
  while (global && !jz_ident_is(name, global->name)) {
    global = global->next;
  }

  return global;
}

static jz_hir_function*
jz_find_function(const jz_checker* checker, const jz_token* name)
{
  jz_hir_function* function = checker->functions;
  while (function && !jz_ident_is(name, function->name)) {
    function = function->next;
  }

  return function;
}

static jz_local*
jz_find_local_in(const jz_scope* scope, const jz_token* name)
{
  jz_binding* binding = scope->bindings;
  while (binding && !jz_ident_is(name, binding->local->name)) {
    binding = binding->next;
  }

  return binding ? binding->local : NULL;
}

static void
jz_check_bind(jz_checker* checker, jz_scope* scope, jz_local* local)
{
  jz_binding* binding = jz_check_new(checker, jz_binding, 1);
  *binding = (jz_binding){.local = local, .next = scope->bindings};
  scope->bindings = binding;
}

/* The scope around a closure keeps the copies, so each local has only one */
static jz_local*
jz_check_capture(jz_checker* checker, jz_scope* scope, jz_local* source)
{
  jz_local* local = jz_check_new(checker, jz_local, 1);
  local->name = source->name;
  local->type = source->type;
  local->is_captured = true;
  jz_check_bind(checker, scope, local);

  jz_closure* closure = scope->closure;
  jz_capture* capture = jz_check_new(checker, jz_capture, 1);
  *capture = (jz_capture){.source = source, .local = local};
  *closure->last_capture = capture;
  closure->last_capture = &capture->next;
  ++closure->capture_count;
  return local;
}

static jz_local*
jz_find_local_from(jz_checker* checker, jz_scope* scope, const jz_token* name)
{
  for (; scope; scope = scope->parent) {
    jz_local* local = jz_find_local_in(scope, name);
    if (local) {
      return local;
    }

    if (scope->closure) {
      local = jz_find_local_from(checker, scope->parent, name);
      return local ? jz_check_capture(checker, scope, local) : NULL;
    }
  }

  return NULL;
}

/* A closure captures the locals from outside of it that this finds */
static jz_local*
jz_find_local(jz_checker* checker, const jz_token* name)
{
  return jz_find_local_from(checker, checker->scope, name);
}

static jz_method*
jz_find_method(const jz_struct_decl* decl, const jz_token* name)
{
  jz_method* method = decl->methods;
  while (method && !jz_ident_is(name, method->name)) {
    method = method->next;
  }

  return method;
}

static bool
jz_find_field(const jz_struct_info* info, const jz_token* name, size_t* out)
{
  for (size_t i = 0; i < info->field_count; ++i) {
    if (jz_ident_is(name, info->field_names[i])) {
      *out = i;
      return true;
    }
  }

  return false;
}

static const jz_type*
jz_check_type(jz_checker* checker, const jz_ast_node* node);

static bool
jz_is_builtin_type(const jz_token* name)
{
  return jz_ident_is(name, "bool") || jz_ident_is(name, "int")
      || jz_ident_is(name, "float") || jz_ident_is(name, "string")
      || jz_ident_is(name, "any") || jz_ident_is(name, "Self");
}

static const jz_type*
jz_check_named_type(jz_checker* checker, const jz_token* name)
{
  if (jz_ident_is(name, "bool")) {
    return &jz_type_bool;
  }
  if (jz_ident_is(name, "int")) {
    return &jz_type_int;
  }
  if (jz_ident_is(name, "float")) {
    return &jz_type_float;
  }
  if (jz_ident_is(name, "string")) {
    return &jz_type_string;
  }
  if (jz_ident_is(name, "Self") && checker->self) {
    return checker->self;
  }
  if (jz_ident_is(name, "any")) {
    if (checker->allows_any) {
      return &jz_type_any;
    }
    jz_check_error(checker, name,
                   "Only parameters of external functions can be `any`");
    return &jz_type_error;
  }

  const jz_struct_decl* structure = jz_find_struct(checker, name);
  if (structure) {
    return structure->type;
  }

  const jz_enum_decl* enumeration = jz_find_enum(checker, name);
  if (enumeration) {
    return enumeration->type;
  }

  if (jz_find_trait(checker, name)) {
    jz_check_error(checker, name,
                   "The trait `%.*s` can't be used as a type yet",
                   jz_ident_args(name));
  } else {
    jz_check_error(checker, name, "Unknown type `%.*s`", jz_ident_args(name));
  }
  return &jz_type_error;
}

static bool
jz_check_key_type(jz_checker* checker,
                  const jz_token* token,
                  const jz_type* type)
{
  switch (type->kind) {
    case JZ_TYPE_ERROR:
    case JZ_TYPE_BOOL:
    case JZ_TYPE_INT:
    case JZ_TYPE_STRING:
    case JZ_TYPE_ENUM:
      return true;
    default: {
      char text[JZ_TYPE_TEXT_MAX];
      jz_check_error(checker, token,
                     "Dictionary keys must be int, bool, string or an enum, "
                     "not %s",
                     jz_type_format(type, text, sizeof(text)));
      return false;
    }
  }
}

static const jz_type*
jz_check_return_type(jz_checker* checker, const jz_ast_node* parent)
{
  const jz_ast_node* node = jz_node_child(parent, JZ_RULE_RETURN_TYPE);
  if (!node) {
    return &jz_type_void;
  }

  return jz_check_type(checker, jz_node_child(node, JZ_RULE_TYPE));
}

static const jz_type*
jz_check_function_type(jz_checker* checker, const jz_ast_node* node)
{
  size_t count = jz_node_count(node, JZ_RULE_TYPE);
  const jz_type** params = jz_check_new(checker, const jz_type*, count);

  size_t i = 0;
  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    if (jz_node_is(jz_node_of(entry), JZ_RULE_TYPE)) {
      params[i++] = jz_check_type(checker, jz_node_of(entry));
    }
  }

  const jz_type* result = jz_check_return_type(checker, node);
  return jz_check_require(
    checker, jz_type_function(checker->types, params, count, result));
}

static const jz_type*
jz_check_type(jz_checker* checker, const jz_ast_node* node)
{
  node = jz_node_first(node);

  switch (node->rule) {
    case JZ_RULE_NAMED_TYPE:
      return jz_check_named_type(checker, jz_node_ident(node));
    case JZ_RULE_OPTIONAL_TYPE: {
      const jz_type* element =
        jz_check_type(checker, jz_node_child(node, JZ_RULE_TYPE));
      if (element->kind == JZ_TYPE_OPTIONAL) {
        jz_check_error(checker, jz_node_token(node),
                       "The type is already optional");
      }
      return jz_check_require(checker,
                              jz_type_optional(checker->types, element));
    }
    case JZ_RULE_ARRAY_TYPE: {
      const jz_type* element =
        jz_check_type(checker, jz_node_child(node, JZ_RULE_TYPE));
      return jz_check_require(checker, jz_type_array(checker->types, element));
    }
    case JZ_RULE_DICT_TYPE: {
      const jz_ast_node* key_node = jz_node_child(node, JZ_RULE_TYPE);
      const jz_type* key = jz_check_type(checker, key_node);
      const jz_type* value = jz_check_type(checker, jz_node_expression(node));
      if (!jz_check_key_type(checker, jz_node_token(key_node), key)) {
        return &jz_type_error;
      }
      return jz_check_require(checker,
                              jz_type_dict(checker->types, key, value));
    }
    default:
      return jz_check_function_type(checker, node);
  }
}

static jz_expr*
jz_check_expr(jz_checker* checker, const jz_ast_node* node);

static jz_expr*
jz_expr_new(jz_checker* checker,
            jz_expr_kind kind,
            const jz_token* token,
            const jz_type* type)
{
  jz_expr* expr = jz_check_new(checker, jz_expr, 1);
  expr->kind = kind;
  expr->line = (uint32_t)token->line;
  expr->type = type;
  return expr;
}

static jz_expr*
jz_expr_error(jz_checker* checker, const jz_token* token)
{
  return jz_expr_new(checker, JZ_EXPR_ERROR, token, &jz_type_error);
}

static inline bool
jz_expr_failed(const jz_expr* expr)
{
  return expr->type->kind == JZ_TYPE_ERROR;
}

static jz_expr*
jz_check_literal(jz_checker* checker, const jz_token* token)
{
  jz_expr* expr;
  switch (token->kind) {
    case JZ_TOKEN_NUMBER_I32:
      expr = jz_expr_new(checker, JZ_EXPR_INT, token, &jz_type_int);
      expr->i32 = token->i32;
      return expr;
    case JZ_TOKEN_NUMBER_F32:
      expr = jz_expr_new(checker, JZ_EXPR_FLOAT, token, &jz_type_float);
      expr->f32 = token->f32;
      return expr;
    case JZ_TOKEN_STRING:
      expr = jz_expr_new(checker, JZ_EXPR_STRING, token, &jz_type_string);
      expr->string = token->string;
      return expr;
    default:
      if (token->keyword == JZ_TOKEN_KEYWORD_NULL) {
        return jz_expr_new(checker, JZ_EXPR_NULL, token, &jz_type_null);
      }
      expr = jz_expr_new(checker, JZ_EXPR_BOOL, token, &jz_type_bool);
      expr->boolean = token->keyword == JZ_TOKEN_KEYWORD_TRUE;
      return expr;
  }
}

static jz_expr*
jz_check_name_expr(jz_checker* checker, const jz_token* name)
{
  jz_local* local = jz_find_local(checker, name);
  if (local) {
    jz_expr* expr = jz_expr_new(checker, JZ_EXPR_LOCAL, name, local->type);
    expr->local = local;
    return expr;
  }

  const jz_global* global = jz_find_global(checker, name);
  if (global) {
    jz_expr* expr = jz_expr_new(checker, JZ_EXPR_GLOBAL, name, global->type);
    expr->global = global;
    if (checker->assignment && checker->assignment->global == global) {
      jz_global_read* read = jz_check_new(checker, jz_global_read, 1);
      *read = (jz_global_read){expr, checker->assignment->reads};
      checker->assignment->reads = read;
    }
    return expr;
  }

  const jz_hir_function* function = jz_find_function(checker, name);
  if (function) {
    if (function->builtin) {
      jz_check_error(checker, name, "`%s` can only be called", function->name);
      return jz_expr_error(checker, name);
    }

    jz_expr* expr =
      jz_expr_new(checker, JZ_EXPR_FUNCTION, name, function->type);
    expr->function = function;
    return expr;
  }

  if (jz_find_struct(checker, name) || jz_find_enum(checker, name)
      || jz_find_trait(checker, name)) {
    jz_check_error(checker, name, "`%.*s` is a type, not a value",
                   jz_ident_args(name));
  } else {
    jz_check_error(checker, name, "Unknown name `%.*s`", jz_ident_args(name));
  }
  return jz_expr_error(checker, name);
}

static jz_expr*
jz_check_unary(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* op = node->unary.op;
  jz_expr* operand = jz_check_expr(checker, node->unary.operand);
  if (jz_expr_failed(operand)) {
    return operand;
  }

  char text[JZ_TYPE_TEXT_MAX];
  if (op->punct == JZ_TOKEN_PUNCT_BANG) {
    if (operand->type->kind != JZ_TYPE_BOOL) {
      jz_check_error(checker, op, "`!` needs a bool, not %s",
                     jz_type_format(operand->type, text, sizeof(text)));
      return jz_expr_error(checker, op);
    }

    jz_expr* expr = jz_expr_new(checker, JZ_EXPR_NOT, op, &jz_type_bool);
    expr->operand = operand;
    return expr;
  }

  if (operand->type->kind != JZ_TYPE_INT
      && operand->type->kind != JZ_TYPE_FLOAT) {
    jz_check_error(checker, op, "`-` needs a number, not %s",
                   jz_type_format(operand->type, text, sizeof(text)));
    return jz_expr_error(checker, op);
  }

  if (operand->kind == JZ_EXPR_INT) {
    operand->i32 = (int32_t)(0u - (uint32_t)operand->i32);
    return operand;
  }

  if (operand->kind == JZ_EXPR_FLOAT) {
    operand->f32 = -operand->f32;
    return operand;
  }

  jz_expr* expr = jz_expr_new(checker, JZ_EXPR_NEGATE, op, operand->type);
  expr->operand = operand;
  return expr;
}

static jz_expr*
jz_expr_new_binary(jz_checker* checker,
                   jz_expr_kind kind,
                   const jz_token* op,
                   const jz_type* type,
                   jz_expr* lhs,
                   jz_expr* rhs)
{
  jz_expr* expr = jz_expr_new(checker, kind, op, type);
  expr->binary.lhs = lhs;
  expr->binary.rhs = rhs;
  return expr;
}

static jz_binary_op
jz_binary_op_of(jz_token_punct punct)
{
  switch (punct) {
    case JZ_TOKEN_PUNCT_PLUS:
    case JZ_TOKEN_PUNCT_PLUS_EQUAL:
      return JZ_BINARY_ADD;
    case JZ_TOKEN_PUNCT_MINUS:
    case JZ_TOKEN_PUNCT_MINUS_EQUAL:
      return JZ_BINARY_SUB;
    case JZ_TOKEN_PUNCT_STAR:
    case JZ_TOKEN_PUNCT_STAR_EQUAL:
      return JZ_BINARY_MUL;
    case JZ_TOKEN_PUNCT_SLASH:
    case JZ_TOKEN_PUNCT_SLASH_EQUAL:
      return JZ_BINARY_DIV;
    case JZ_TOKEN_PUNCT_PERCENT:
    case JZ_TOKEN_PUNCT_PERCENT_EQUAL:
      return JZ_BINARY_MOD;
    case JZ_TOKEN_PUNCT_EQUAL_EQUAL:
      return JZ_BINARY_EQ;
    case JZ_TOKEN_PUNCT_BANG_EQUAL:
      return JZ_BINARY_NE;
    case JZ_TOKEN_PUNCT_LESS:
      return JZ_BINARY_LT;
    case JZ_TOKEN_PUNCT_LESS_EQUAL:
      return JZ_BINARY_LE;
    case JZ_TOKEN_PUNCT_GREATER:
      return JZ_BINARY_GT;
    default:
      return JZ_BINARY_GE;
  }
}

static jz_expr*
jz_check_coalesce(jz_checker* checker,
                  const jz_token* op,
                  jz_expr* lhs,
                  jz_expr* rhs)
{
  char text[JZ_TYPE_TEXT_MAX];
  const jz_type* inner = lhs->type;
  if (inner->kind == JZ_TYPE_OPTIONAL) {
    inner = inner->element;
  } else if (inner->kind != JZ_TYPE_NULL) {
    jz_check_error(checker, op,
                   "`??` needs an optional on the left, %s is never null",
                   jz_type_format(inner, text, sizeof(text)));
    return jz_expr_error(checker, op);
  }

  const jz_type* type;
  bool ok = jz_type_join(checker->types, inner, rhs->type, &type);
  jz_check_require(checker, ok ? op : NULL);
  if (!type) {
    jz_check_assignable(checker, op, rhs->type, inner,
                        "The right side of `??`");
    return jz_expr_error(checker, op);
  }

  return jz_expr_new_binary(checker, JZ_EXPR_COALESCE, op, type, lhs, rhs);
}

static jz_expr*
jz_check_operator(jz_checker* checker,
                  const jz_token* op,
                  jz_expr* lhs,
                  jz_expr* rhs)
{
  if (jz_expr_failed(lhs) || jz_expr_failed(rhs)) {
    return jz_expr_error(checker, op);
  }

  const char* spelling = jz_token_punct_spelling(op->punct);
  char lhs_text[JZ_TYPE_TEXT_MAX];
  char rhs_text[JZ_TYPE_TEXT_MAX];
  jz_type_format(lhs->type, lhs_text, sizeof(lhs_text));
  jz_type_format(rhs->type, rhs_text, sizeof(rhs_text));

  switch (op->punct) {
    case JZ_TOKEN_PUNCT_QUESTION_QUESTION:
      return jz_check_coalesce(checker, op, lhs, rhs);
    case JZ_TOKEN_PUNCT_AMP_AMP:
    case JZ_TOKEN_PUNCT_PIPE_PIPE: {
      if (lhs->type->kind != JZ_TYPE_BOOL || rhs->type->kind != JZ_TYPE_BOOL) {
        jz_check_error(checker, op, "`%s` needs two bools, not %s and %s",
                       spelling, lhs_text, rhs_text);
        return jz_expr_error(checker, op);
      }
      jz_expr_kind kind = op->punct == JZ_TOKEN_PUNCT_AMP_AMP ? JZ_EXPR_AND
                                                              : JZ_EXPR_OR;
      return jz_expr_new_binary(checker, kind, op, &jz_type_bool, lhs, rhs);
    }
    default:
      break;
  }

  jz_binary_op kind = jz_binary_op_of(op->punct);
  const jz_type* type = kind >= JZ_BINARY_EQ ? &jz_type_bool : lhs->type;
  if (kind == JZ_BINARY_EQ || kind == JZ_BINARY_NE) {
    if (lhs->type->kind == JZ_TYPE_VOID
        || (!jz_type_assignable(lhs->type, rhs->type)
            && !jz_type_assignable(rhs->type, lhs->type))) {
      jz_check_error(checker, op, "`%s` can't compare %s and %s",
                     spelling, lhs_text, rhs_text);
      return jz_expr_error(checker, op);
    }
  } else if (lhs->type != rhs->type
             || (lhs->type->kind != JZ_TYPE_INT
                 && lhs->type->kind != JZ_TYPE_FLOAT
                 && (kind != JZ_BINARY_ADD
                     || lhs->type->kind != JZ_TYPE_STRING))) {
    jz_check_error(checker, op, "`%s` needs two %s, not %s and %s", spelling,
                   kind == JZ_BINARY_ADD ? "ints, two floats or two strings"
                                         : "ints or two floats",
                   lhs_text, rhs_text);
    return jz_expr_error(checker, op);
  }

  jz_expr* expr =
    jz_expr_new_binary(checker, JZ_EXPR_BINARY, op, type, lhs, rhs);
  expr->binary.op = kind;
  return expr;
}

static jz_expr*
jz_check_binary(jz_checker* checker, const jz_ast_node* node)
{
  jz_expr* lhs = jz_check_expr(checker, node->binary.lhs);
  jz_expr* rhs = jz_check_expr(checker, node->binary.rhs);
  return jz_check_operator(checker, node->binary.op, lhs, rhs);
}

static jz_expr*
jz_check_cast(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* token = jz_node_token(node->cast.type);
  jz_expr* operand = jz_check_expr(checker, node->cast.operand);
  const jz_type* to = jz_check_type(checker, node->cast.type);
  if (jz_expr_failed(operand) || to->kind == JZ_TYPE_ERROR) {
    return jz_expr_error(checker, token);
  }

  /* Values look the same either way, only the static type changes */
  if (jz_type_assignable(operand->type, to)) {
    operand->type = to;
    return operand;
  }

  const jz_type* from = operand->type;
  if ((from->kind == JZ_TYPE_INT && to->kind == JZ_TYPE_FLOAT)
      || (from->kind == JZ_TYPE_FLOAT && to->kind == JZ_TYPE_INT)) {
    jz_expr* expr = jz_expr_new(checker, JZ_EXPR_CONVERT, token, to);
    expr->operand = operand;
    return expr;
  }

  char source[JZ_TYPE_TEXT_MAX];
  char target[JZ_TYPE_TEXT_MAX];
  jz_check_error(checker, token, "Can't cast %s to %s%s",
                 jz_type_format(from, source, sizeof(source)),
                 jz_type_format(to, target, sizeof(target)),
                 from->kind == JZ_TYPE_OPTIONAL
                   ? ", use `??` to handle null"
                   : "");
  return jz_expr_error(checker, token);
}

static const jz_enum_decl*
jz_check_enum_name(jz_checker* checker, const jz_ast_node* node)
{
  if (!jz_node_is(node, JZ_RULE_NAME)) {
    return NULL;
  }

  const jz_token* name = jz_node_ident(node);
  if (jz_find_local(checker, name) || jz_find_global(checker, name)) {
    return NULL;
  }

  return jz_find_enum(checker, name);
}

static jz_expr*
jz_check_enum_member(jz_checker* checker,
                     const jz_enum_decl* decl,
                     const jz_token* name)
{
  for (size_t i = 0; i < decl->info->member_count; ++i) {
    if (jz_ident_is(name, decl->info->members[i].name)) {
      jz_expr* expr = jz_expr_new(checker, JZ_EXPR_ENUM, name, decl->type);
      expr->member = i;
      return expr;
    }
  }

  jz_check_error(checker, name, "The enum `%s` has no member `%.*s`",
                 decl->info->name, jz_ident_args(name));
  return jz_expr_error(checker, name);
}

static jz_expr*
jz_check_field_of(jz_checker* checker, jz_expr* object, const jz_token* name)
{
  if (jz_expr_failed(object)) {
    return object;
  }

  char text[JZ_TYPE_TEXT_MAX];
  jz_type_format(object->type, text, sizeof(text));

  size_t field;
  if (object->type->kind == JZ_TYPE_STRUCT
      && jz_find_field(object->type->struct_info, name, &field)) {
    const jz_type* type = object->type->struct_info->field_types[field];
    jz_expr* expr = jz_expr_new(checker, JZ_EXPR_FIELD, name, type);
    expr->field.object = object;
    expr->field.field = field;
    return expr;
  }

  if (object->type->kind == JZ_TYPE_OPTIONAL) {
    jz_check_error(checker, name,
                   "The value is %s and may be null, use `??` first", text);
  } else if (object->type->kind == JZ_TYPE_STRUCT
             && jz_find_method(jz_struct_of(checker, object->type), name)) {
    jz_check_error(checker, name, "The method `%.*s` can only be called",
                   jz_ident_args(name));
  } else {
    jz_check_error(checker, name, "%s has no field `%.*s`",
                   text, jz_ident_args(name));
  }
  return jz_expr_error(checker, name);
}

static jz_expr*
jz_check_member(jz_checker* checker, const jz_ast_node* node)
{
  const jz_enum_decl* decl = jz_check_enum_name(checker, node->member.object);
  if (decl) {
    return jz_check_enum_member(checker, decl, node->member.name);
  }

  jz_expr* object = jz_check_expr(checker, node->member.object);
  return jz_check_field_of(checker, object, node->member.name);
}

static jz_expr*
jz_check_index(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* token = jz_node_token(node->index.index);
  jz_expr* object = jz_check_expr(checker, node->index.object);
  jz_expr* index = jz_check_expr(checker, node->index.index);
  if (jz_expr_failed(object) || jz_expr_failed(index)) {
    return jz_expr_error(checker, token);
  }

  const jz_type* type;
  if (object->type->kind == JZ_TYPE_ARRAY) {
    if (!jz_check_assignable(checker, token, index->type, &jz_type_int,
                             "An array index")) {
      return jz_expr_error(checker, token);
    }
    type = object->type->element;
  } else if (object->type->kind == JZ_TYPE_DICT) {
    if (!jz_check_assignable(checker, token, index->type,
                             object->type->dict.key, "The key")) {
      return jz_expr_error(checker, token);
    }
    type = jz_check_require(
      checker, jz_type_optional(checker->types, object->type->dict.value));
  } else {
    char text[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, token, "%s can't be indexed",
                   jz_type_format(object->type, text, sizeof(text)));
    return jz_expr_error(checker, token);
  }

  jz_expr* expr = jz_expr_new(checker, JZ_EXPR_INDEX, token, type);
  expr->index.object = object;
  expr->index.index = index;
  return expr;
}

static bool
jz_check_args(jz_checker* checker,
              const jz_ast_node* node,
              const jz_token* token,
              const jz_hir_function* function,
              const jz_type* type,
              jz_call_arg* args,
              size_t first_slot)
{
  size_t param_count = type->function.param_count;
  size_t arg_count = first_slot;
  bool ok = true;

  jz_list_entry* entry;
  jz_list_for_each(entry, &node->call.args) {
    const jz_ast_node* arg = jz_node_of(entry);
    size_t slot = arg_count;

    if (jz_node_is(arg, JZ_RULE_NAMED_ARG)) {
      const jz_token* name = jz_node_ident(arg);
      if (!function) {
        jz_check_error(checker, name,
                       "Named arguments need a function that is known by name");
        return false;
      }

      slot = first_slot;
      while (slot < param_count
             && !jz_ident_is(name, function->params[slot].name)) {
        ++slot;
      }

      if (slot == param_count) {
        jz_check_error(checker, name, "`%s` has no parameter `%.*s`",
                       function->name, jz_ident_args(name));
        return false;
      }

      for (size_t i = first_slot; i < arg_count; ++i) {
        if (args[i].slot == slot) {
          jz_check_error(checker, name, "`%.*s` is given twice",
                         jz_ident_args(name));
          return false;
        }
      }
      arg = jz_node_expression(arg);
    }

    jz_expr* value = jz_check_expr(checker, arg);
    if (slot < param_count) {
      char what[128];
      if (function) {
        jz_utf8_format(what, sizeof(what), "The argument `%s`",
                       function->params[slot].name);
      } else {
        snprintf(what, sizeof(what), "Argument %zu", slot + 1);
      }

      ok &= jz_check_assignable(checker, jz_node_token(arg), value->type,
                                type->function.params[slot], what);
      args[arg_count] = (jz_call_arg){.value = value, .slot = slot};
    }
    ++arg_count;
  }

  if (arg_count != param_count) {
    size_t expected = param_count - first_slot;
    jz_check_error(checker, token, "Expected %zu argument%s, not %zu",
                   expected, expected == 1 ? "" : "s", arg_count - first_slot);
    return false;
  }

  return ok;
}

/* The methods that every value has. The members of a struct come first */
static const jz_hir_function*
jz_find_any_method(const jz_checker* checker,
                   const jz_type* type,
                   const jz_token* name)
{
  size_t field;
  if (type->kind == JZ_TYPE_ERROR || type->kind == JZ_TYPE_VOID
      || type->kind == JZ_TYPE_OPTIONAL
      || (type->kind == JZ_TYPE_STRUCT
          && jz_find_field(type->struct_info, name, &field))) {
    return NULL;
  }

  return jz_ident_is(name, "toJson")   ? checker->to_json
       : jz_ident_is(name, "toString") ? checker->to_string
                                       : NULL;
}

static jz_expr*
jz_expr_new_call(jz_checker* checker,
                 const jz_token* token,
                 const jz_hir_function* function,
                 const jz_type* result)
{
  jz_expr* expr = jz_expr_new(checker, JZ_EXPR_CALL, token, result);
  expr->call.function = function;
  if (checker->assignment && !(function && function->external)) {
    checker->assignment->calls_script = true;
  }

  return expr;
}

static jz_expr*
jz_check_call(jz_checker* checker, const jz_ast_node* node)
{
  const jz_ast_node* callee_node = node->call.callee;
  const jz_token* token = jz_node_token(callee_node);
  const jz_hir_function* function = NULL;
  jz_expr* callee = NULL;
  jz_expr* self = NULL;

  if (callee_node->kind == JZ_AST_NODE_MEMBER
      && !jz_check_enum_name(checker, callee_node->member.object)) {
    jz_expr* object = jz_check_expr(checker, callee_node->member.object);
    if (object->type->kind == JZ_TYPE_STRUCT) {
      const jz_method* method =
        jz_find_method(jz_struct_of(checker, object->type), token);
      if (method) {
        function = method->function;
        self = object;
      }
    }
    if (!function) {
      function = jz_find_any_method(checker, object->type, token);
      self = function ? object : NULL;
    }
    if (!function) {
      size_t field;
      if (object->type->kind == JZ_TYPE_STRUCT
          && !jz_find_field(object->type->struct_info, token, &field)) {
        jz_check_error(checker, token, "%s has no method `%.*s`",
                       object->type->struct_info->name, jz_ident_args(token));
        callee = jz_expr_error(checker, token);
      } else {
        callee = jz_check_field_of(checker, object, token);
      }
    }
  } else if (jz_node_is(callee_node, JZ_RULE_NAME)
             && !jz_find_local(checker, token)
             && !jz_find_global(checker, token)) {
    function = jz_find_function(checker, token);
  }

  if (!function && !callee) {
    callee = jz_check_expr(checker, callee_node);
  }

  const jz_type* type = function ? function->type : callee->type;
  if (type->kind != JZ_TYPE_FUNCTION) {
    if (type->kind != JZ_TYPE_ERROR) {
      char text[JZ_TYPE_TEXT_MAX];
      jz_check_error(checker, token, "%s can't be called",
                     jz_type_format(type, text, sizeof(text)));
    }
    jz_list_entry* entry;
    jz_list_for_each(entry, &node->call.args) {
      const jz_ast_node* arg = jz_node_of(entry);
      if (jz_node_is(arg, JZ_RULE_NAMED_ARG)) {
        arg = jz_node_expression(arg);
      }
      jz_check_expr(checker, arg);
    }
    return jz_expr_error(checker, token);
  }

  jz_expr* expr =
    jz_expr_new_call(checker, token, function, type->function.result);
  size_t count = type->function.param_count;
  expr->call.callee = callee;
  expr->call.args = jz_check_new(checker, jz_call_arg, count);
  expr->call.arg_count = count;
  if (self) {
    expr->call.args[0] = (jz_call_arg){.value = self, .slot = 0};
  }

  if (function == checker->to_json && jz_list_is_empty(&node->call.args)) {
    jz_expr* compact =
      jz_expr_new(checker, JZ_EXPR_NULL, token, &jz_type_null);
    expr->call.args[1] = (jz_call_arg){.value = compact, .slot = 1};
    return expr;
  }

  jz_check_args(checker, node, token, function, type,
                expr->call.args, self ? 1 : 0);
  return expr;
}

/* Other defaults become functions, so that they can't expand forever */
static bool
jz_is_literal_default(const jz_ast_node* node)
{
  if (node->kind == JZ_AST_NODE_UNARY) {
    node = node->unary.operand;
  }

  return jz_node_is(node, JZ_RULE_LITERAL);
}

static jz_expr*
jz_check_default(jz_checker* checker,
                 const jz_struct_decl* decl,
                 size_t field,
                 const jz_token* token)
{
  const jz_hir_function* function = decl->default_functions[field];
  if (!function) {
    return jz_check_expr(checker, decl->defaults[field]);
  }

  return jz_expr_new_call(checker, token, function,
                          decl->info->field_types[field]);
}

static const jz_type*
jz_check_field_path(jz_checker* checker,
                    const jz_type* type,
                    const jz_ast_node* node,
                    jz_field_init* init)
{
  init->path_length = 1 + jz_node_count(node, JZ_RULE_PATH_TAIL);
  uint8_t* path = jz_check_new(checker, uint8_t, init->path_length);
  init->path = path;

  size_t i = 0;
  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    const jz_ast_node* child = jz_node_of(entry);
    const jz_token* name =
      child->kind == JZ_AST_NODE_TOKEN ? child->token : jz_node_ident(child);

    size_t field;
    if (type->kind != JZ_TYPE_STRUCT
        || !jz_find_field(type->struct_info, name, &field)) {
      if (type->kind != JZ_TYPE_ERROR) {
        char text[JZ_TYPE_TEXT_MAX];
        jz_check_error(checker, name, "%s has no field `%.*s`",
                       jz_type_format(type, text, sizeof(text)),
                       jz_ident_args(name));
      }
      return NULL;
    }

    path[i++] = (uint8_t)field;
    type = type->struct_info->field_types[field];
  }

  return type;
}

static bool
jz_check_field_order(jz_checker* checker,
                     const jz_token* token,
                     const jz_field_init* inits,
                     size_t count,
                     const jz_field_init* init)
{
  for (size_t i = 0; i < count; ++i) {
    if (inits[i].path_length >= init->path_length
        && memcmp(inits[i].path, init->path, init->path_length) == 0) {
      jz_check_error(checker, token, "The field is already set");
      return false;
    }
  }

  return true;
}

static jz_expr*
jz_check_struct_literal(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* name = jz_node_ident(node);
  const jz_type* type = jz_check_named_type(checker, name);
  if (type->kind != JZ_TYPE_STRUCT || type->struct_info->external) {
    if (type->kind != JZ_TYPE_ERROR) {
      jz_check_error(checker, name, "`%.*s` can't be created with a literal",
                     jz_ident_args(name));
    }
    return jz_expr_error(checker, name);
  }

  const jz_struct_decl* decl = jz_struct_of(checker, type);
  const jz_struct_info* info = decl->info;
  size_t given_count = jz_node_count(node, JZ_RULE_FIELD_INIT);

  jz_expr* expr = jz_expr_new(checker, JZ_EXPR_STRUCT, name, type);
  jz_field_init* inits =
    jz_check_new(checker, jz_field_init, given_count + info->field_count);
  size_t init_count = 0;
  bool* ready = jz_check_new(checker, bool, info->field_count);
  bool* whole = jz_check_new(checker, bool, info->field_count);
  bool ok = true;

  bool first = true;
  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    const jz_ast_node* child = jz_node_of(entry);
    if (jz_node_is(child, JZ_RULE_SPREAD)) {
      const jz_token* token = jz_node_token(child);
      if (!first) {
        jz_check_error(checker, token,
                       "The spread must be the first item of a struct literal");
        ok = false;
        continue;
      }
      expr->structure.base = jz_check_expr(checker, jz_node_expression(child));
      ok &= jz_check_assignable(checker, token, expr->structure.base->type,
                                type, "The spread");
      memset(ready, true, info->field_count * sizeof(bool));
      first = false;
    } else if (jz_node_is(child, JZ_RULE_FIELD_INIT)) {
      const jz_ast_node* path = jz_node_child(child, JZ_RULE_PATH);
      size_t field;
      if (!jz_node_child(path, JZ_RULE_PATH_TAIL)
          && jz_find_field(info, jz_node_ident(path), &field)) {
        whole[field] = true;
      }
      first = false;
    }
  }

  for (size_t i = 0; i < info->field_count && !expr->structure.base; ++i) {
    if (!whole[i] && decl->defaults[i]) {
      uint8_t* path = jz_check_new(checker, uint8_t, 1);
      path[0] = (uint8_t)i;
      inits[init_count++] = (jz_field_init){
        .path = path,
        .path_length = 1,
        .value = jz_check_default(checker, decl, i, name),
      };
      ready[i] = true;
    }
  }

  jz_field_init* given = inits + init_count;
  size_t count = 0;
  jz_list_for_each(entry, &node->children) {
    const jz_ast_node* child = jz_node_of(entry);
    if (!jz_node_is(child, JZ_RULE_FIELD_INIT)) {
      continue;
    }

    const jz_token* token = jz_node_token(child);
    jz_field_init init = {0};
    const jz_type* field_type = jz_check_field_path(
      checker, type, jz_node_child(child, JZ_RULE_PATH), &init);
    const jz_ast_node* value_node = jz_node_expression(child);
    init.value = jz_check_expr(checker, value_node);
    if (!field_type) {
      ok = false;
      continue;
    }

    const jz_token* value_token = jz_node_token(value_node);
    ok &= jz_check_assignable(checker, value_token, init.value->type,
                              field_type, "The field");
    ok &= jz_check_field_order(checker, token, given, count, &init);
    if (init.path_length > 1 && !ready[init.path[0]]) {
      jz_check_error(checker, token, "`%s` needs a value before its fields",
                     info->field_names[init.path[0]]);
      ok = false;
    }

    ready[init.path[0]] = true;
    given[count++] = init;
  }

  for (size_t i = 0; i < info->field_count && ok; ++i) {
    if (!ready[i]) {
      jz_check_error(checker, name, "The field `%s` is missing",
                     info->field_names[i]);
    }
  }

  expr->structure.inits = inits;
  expr->structure.init_count = init_count + count;
  return expr;
}

static bool
jz_check_widen(jz_checker* checker,
               const jz_token* token,
               const jz_type** type,
               const jz_type* other)
{
  if (!*type) {
    *type = other;
    return true;
  }

  const jz_type* joined;
  bool ok = jz_type_join(checker->types, *type, other, &joined);
  jz_check_require(checker, ok ? token : NULL);
  if (joined) {
    *type = joined;
    return true;
  }

  char first[JZ_TYPE_TEXT_MAX];
  char second[JZ_TYPE_TEXT_MAX];
  jz_check_error(checker, token, "Items must have the same type, not %s and %s",
                 jz_type_format(*type, first, sizeof(first)),
                 jz_type_format(other, second, sizeof(second)));
  return false;
}

static bool
jz_check_has_value(jz_checker* checker,
                   const jz_token* token,
                   const jz_expr* expr)
{
  if (expr->type->kind == JZ_TYPE_VOID) {
    jz_check_error(checker, token, "The expression has no value");
    return false;
  }

  return !jz_expr_failed(expr);
}

static jz_expr*
jz_check_collection(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* token = jz_node_token(node);
  jz_collection_item* items = NULL;
  size_t count = 0;

  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    count += jz_node_of(entry)->kind != JZ_AST_NODE_TOKEN;
  }
  items = jz_check_new(checker, jz_collection_item, count);

  bool ok = true;
  bool only_spreads = true;
  bool dict = node->rule != JZ_RULE_ARRAY;
  size_t i = 0;
  jz_list_for_each(entry, &node->children) {
    const jz_ast_node* child = jz_node_of(entry);
    if (child->kind == JZ_AST_NODE_TOKEN) {
      continue;
    }

    jz_collection_item* item = &items[i++];
    const jz_ast_node* value = child;
    if (jz_node_is(child, JZ_RULE_SPREAD)) {
      item->spread = true;
      value = jz_node_expression(child);
    } else {
      only_spreads = false;
      if (jz_node_is(child, JZ_RULE_DICT_PAIR)) {
        const jz_ast_node* key = jz_node_first(child);
        const jz_token* key_token = jz_node_token(key);
        item->key = jz_check_expr(checker, key);
        ok &= jz_check_has_value(checker, key_token, item->key)
           && jz_check_key_type(checker, key_token, item->key->type);
        value = jz_node_expression(child);
      }
    }
    item->value = jz_check_expr(checker, value);
    ok &= jz_check_has_value(checker, jz_node_token(value), item->value);
  }

  if (!ok) {
    return jz_expr_error(checker, token);
  }

  /* `[..scores]` looks like an array until the types are known */
  if (only_spreads && count > 0) {
    jz_type_kind kind = items[0].value->type->kind;
    dict = kind == JZ_TYPE_DICT || kind == JZ_TYPE_EMPTY_DICT;
  }

  const jz_type* key = NULL;
  const jz_type* element = NULL;
  i = 0;
  jz_list_for_each(entry, &node->children) {
    if (jz_node_of(entry)->kind == JZ_AST_NODE_TOKEN) {
      continue;
    }

    const jz_token* item_token = jz_node_token(jz_node_of(entry));
    const jz_collection_item* item = &items[i++];
    const jz_type* item_key = item->key ? item->key->type : NULL;
    const jz_type* item_value = item->value->type;
    if (item->spread) {
      jz_type_kind kind = item_value->kind;
      if (kind == (dict ? JZ_TYPE_EMPTY_DICT : JZ_TYPE_EMPTY_ARRAY)) {
        continue;
      }
      if (kind != (dict ? JZ_TYPE_DICT : JZ_TYPE_ARRAY)) {
        char text[JZ_TYPE_TEXT_MAX];
        jz_check_error(checker, item_token, "Can't spread %s into %s",
                       jz_type_format(item_value, text, sizeof(text)),
                       dict ? "a dictionary" : "an array");
        return jz_expr_error(checker, token);
      }
      item_key = dict ? item_value->dict.key : NULL;
      item_value = dict ? item_value->dict.value : item_value->element;
    }

    if (dict && key && key != item_key) {
      char first[JZ_TYPE_TEXT_MAX];
      char second[JZ_TYPE_TEXT_MAX];
      jz_check_error(checker, item_token,
                     "Keys must have the same type, not %s and %s",
                     jz_type_format(key, first, sizeof(first)),
                     jz_type_format(item_key, second, sizeof(second)));
      return jz_expr_error(checker, token);
    }
    key = item_key;

    if (!jz_check_widen(checker, item_token, &element, item_value)) {
      return jz_expr_error(checker, token);
    }
  }

  const jz_type* type = dict ? &jz_type_empty_dict : &jz_type_empty_array;
  if (element) {
    type = jz_check_require(
      checker, dict ? jz_type_dict(checker->types, key, element)
                    : jz_type_array(checker->types, element));
  }

  jz_expr* expr =
    jz_expr_new(checker, dict ? JZ_EXPR_DICT : JZ_EXPR_ARRAY, token, type);
  expr->collection.items = items;
  expr->collection.item_count = count;
  return expr;
}

static const jz_type**
jz_check_params(jz_checker* checker,
                const jz_ast_node* node,
                const jz_type* self,
                bool external,
                jz_local* params);

static jz_hir_function*
jz_check_add_function(jz_checker* checker,
                      const char* name,
                      const jz_token* token);

static jz_stmt*
jz_stmt_new(jz_checker* checker, jz_stmt_kind kind, const jz_token* token);

static jz_stmt*
jz_check_statements(jz_checker* checker, const jz_ast_node* node);

static bool
jz_always_returns(const jz_stmt* stmt);

/* The result has no type of its own in the code, so all of them are joined */
static void
jz_check_closure_result(jz_checker* checker,
                        const jz_token* token,
                        const jz_type* type)
{
  jz_closure* closure = checker->closure;
  if (!closure->result) {
    closure->result = type;
    closure->result_token = token;
    return;
  }

  const jz_type* joined;
  bool ok = jz_type_join(checker->types, closure->result, type, &joined);
  jz_check_require(checker, ok ? token : NULL);
  if (!joined) {
    char first[JZ_TYPE_TEXT_MAX];
    char second[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, token,
                   "A closure must always return the same type, not %s and %s",
                   jz_type_format(closure->result, first, sizeof(first)),
                   jz_type_format(type, second, sizeof(second)));
    joined = &jz_type_error;
  }
  closure->result = joined;
}

static void
jz_check_closure_body(jz_checker* checker,
                      const jz_ast_node* node,
                      jz_hir_function* function)
{
  jz_closure* closure = checker->closure;
  if (!jz_node_is(node, JZ_RULE_BLOCK)) {
    const jz_token* token = jz_node_token(node);
    function->body = jz_stmt_new(checker, JZ_STMT_RETURN, token);
    function->body->value = jz_check_expr(checker, node);
    jz_check_closure_result(checker, token, function->body->value->type);
  } else {
    function->body = jz_check_statements(checker, node);
    if (!closure->result) {
      closure->result = &jz_type_void;
    } else if (closure->result->kind != JZ_TYPE_VOID
               && !jz_always_returns(function->body)) {
      jz_check_error(checker, jz_node_of(node->children.prev)->token,
                     "The closure must return a value on every path");
    }
  }

  if (!jz_type_is_known(closure->result)) {
    char text[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, closure->result_token,
                   "The type of %s is not known here, add one with `as`",
                   jz_type_format(closure->result, text, sizeof(text)));
    closure->result = &jz_type_error;
  }
}

/* It becomes a function whose captured values follow its parameters */
static jz_expr*
jz_check_closure(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* token = jz_node_token(node);
  size_t param_count = jz_node_count(node, JZ_RULE_PARAM);
  jz_local* params = jz_check_new(checker, jz_local, param_count);
  const jz_type** types = jz_check_params(checker, node, NULL, false, params);
  jz_hir_function* function = jz_check_add_function(checker, "closure", token);
  function->params = params;
  function->param_count = param_count;

  jz_closure closure = {0};
  closure.last_capture = &closure.captures;
  jz_scope outside = {.parent = checker->scope, .closure = &closure};
  jz_scope scope = {.parent = &outside};
  bool ok = true;
  for (size_t i = 0; i < param_count; ++i) {
    ok &= types[i]->kind != JZ_TYPE_ERROR;
    jz_check_bind(checker, &scope, &params[i]);
  }

  /* The body runs later, so the code around it doesn't matter there */
  jz_closure* parent = checker->closure;
  jz_global_assignment* assignment = checker->assignment;
  int loop_depth = checker->loop_depth;
  checker->closure = &closure;
  checker->assignment = NULL;
  checker->loop_depth = 0;
  checker->scope = &scope;
  jz_check_closure_body(checker, jz_node_expression(node), function);
  checker->scope = outside.parent;
  checker->loop_depth = loop_depth;
  checker->assignment = assignment;
  checker->closure = parent;

  function->type = jz_check_require(
    checker,
    jz_type_function(checker->types, types, param_count, closure.result));
  if (!ok || closure.result->kind == JZ_TYPE_ERROR) {
    return jz_expr_error(checker, token);
  }

  if (closure.capture_count == 0) {
    jz_expr* expr =
      jz_expr_new(checker, JZ_EXPR_FUNCTION, token, function->type);
    expr->function = function;
    return expr;
  }

  jz_expr* expr = jz_expr_new(checker, JZ_EXPR_CLOSURE, token, function->type);
  expr->closure.function = function;
  expr->closure.captures =
    jz_check_new(checker, jz_expr*, closure.capture_count);
  function->captures = jz_check_new(checker, jz_local*, closure.capture_count);
  for (const jz_capture* capture = closure.captures; capture;
       capture = capture->next) {
    jz_expr* value =
      jz_expr_new(checker, JZ_EXPR_LOCAL, token, capture->source->type);
    value->local = capture->source;
    expr->closure.captures[function->capture_count] = value;
    function->captures[function->capture_count++] = capture->local;
  }
  return expr;
}

static jz_expr*
jz_check_expr(jz_checker* checker, const jz_ast_node* node)
{
  switch (node->kind) {
    case JZ_AST_NODE_BINARY:
      return jz_check_binary(checker, node);
    case JZ_AST_NODE_UNARY:
      return jz_check_unary(checker, node);
    case JZ_AST_NODE_CAST:
      return jz_check_cast(checker, node);
    case JZ_AST_NODE_MEMBER:
      return jz_check_member(checker, node);
    case JZ_AST_NODE_INDEX:
      return jz_check_index(checker, node);
    case JZ_AST_NODE_CALL:
      return jz_check_call(checker, node);
    case JZ_AST_NODE_RULE:
      break;
    default:
      return jz_expr_error(checker, node->token);
  }

  switch (node->rule) {
    case JZ_RULE_LITERAL:
      return jz_check_literal(checker, jz_node_token(node));
    case JZ_RULE_NAME:
      return jz_check_name_expr(checker, jz_node_ident(node));
    case JZ_RULE_GROUP:
      return jz_check_expr(checker, jz_node_expression(node));
    case JZ_RULE_STRUCT_LITERAL:
      return jz_check_struct_literal(checker, node);
    case JZ_RULE_CLOSURE:
      return jz_check_closure(checker, node);
    default:
      return jz_check_collection(checker, node);
  }
}

static jz_stmt*
jz_stmt_new(jz_checker* checker, jz_stmt_kind kind, const jz_token* token)
{
  jz_stmt* stmt = jz_check_new(checker, jz_stmt, 1);
  stmt->kind = kind;
  stmt->line = (uint32_t)token->line;
  return stmt;
}

static jz_local*
jz_check_declare_local(jz_checker* checker,
                       const jz_token* name,
                       const jz_type* type)
{
  if (jz_find_local_in(checker->scope, name)) {
    jz_check_error(checker, name, "`%.*s` is already declared in this block",
                   jz_ident_args(name));
  }

  jz_local* local = jz_check_new(checker, jz_local, 1);
  local->name = jz_check_name(checker, name);
  local->type = type;

  jz_check_bind(checker, checker->scope, local);
  return local;
}

static const jz_global*
jz_check_declare_global(jz_checker* checker,
                        const jz_token* name,
                        const jz_type* type)
{
  const jz_hir_function* function = jz_find_function(checker, name);
  if (jz_find_global(checker, name) || (function && !function->builtin)) {
    jz_check_error(checker, name, "`%.*s` is already declared",
                   jz_ident_args(name));
  }

  jz_global* global = jz_check_new(checker, jz_global, 1);
  global->name = jz_check_name(checker, name);
  global->type = type;
  global->index = checker->global_count++;
  global->next = checker->globals;
  checker->globals = global;
  return global;
}

static jz_stmt*
jz_check_let(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* name = jz_node_ident(node);
  const jz_ast_node* value_node = jz_node_expression(node);
  const jz_token* token = jz_node_token(value_node);
  jz_expr* value = jz_check_expr(checker, value_node);

  const jz_type* type = value->type;
  if (!jz_check_has_value(checker, token, value)) {
    type = &jz_type_error;
  } else if (!jz_type_is_known(type)) {
    char text[JZ_TYPE_TEXT_MAX];
    jz_type_format(type, text, sizeof(text));
    jz_check_error(checker, token,
                   "The type of %s is not known here, add one with `as`", text);
    type = &jz_type_error;
  }

  jz_stmt* stmt;
  if (checker->scope) {
    stmt = jz_stmt_new(checker, JZ_STMT_LET_LOCAL, name);
    stmt->local = jz_check_declare_local(checker, name, type);
  } else {
    stmt = jz_stmt_new(checker, JZ_STMT_LET_GLOBAL, name);
    stmt->global = jz_check_declare_global(checker, name, type);
  }
  stmt->value = value;
  return stmt;
}

/* The variable keeps the type that its declaration gave it */
static jz_expr*
jz_check_new_value(jz_checker* checker,
                   const jz_ast_node* node,
                   const jz_type* type)
{
  const jz_token* name = jz_node_ident(node);
  const jz_token* op = jz_node_of(node->children.next->next)->token;
  const jz_ast_node* value_node = jz_node_expression(node);

  /* a += b is a = a + (b) */
  jz_expr* value;
  if (op->punct == JZ_TOKEN_PUNCT_EQUAL) {
    value = jz_check_expr(checker, value_node);
  } else {
    jz_expr* old = jz_check_name_expr(checker, name);
    value = jz_check_operator(checker, op, old,
                              jz_check_expr(checker, value_node));
  }

  char what[128];
  jz_utf8_format(what, sizeof(what), "The new value of `%.*s`",
                 jz_ident_args(name));
  jz_check_assignable(checker, jz_node_token(value_node), value->type, type,
                      what);
  return value;
}

static jz_stmt*
jz_check_assign_global(jz_checker* checker,
                       const jz_ast_node* node,
                       jz_global* global)
{
  jz_global_assignment assignment = {.global = global};
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_ASSIGN_GLOBAL,
                              jz_node_ident(node));
  checker->assignment = &assignment;
  stmt->value = jz_check_new_value(checker, node, global->type);
  checker->assignment = NULL;
  stmt->global = global;
  global->is_assigned = true;

  if (assignment.reads && !assignment.calls_script) {
    stmt->local = jz_check_new(checker, jz_local, 1);
    stmt->local->name = global->name;
    stmt->local->type = global->type;
    for (jz_global_read* read = assignment.reads; read; read = read->next) {
      read->expr->kind = JZ_EXPR_LOCAL;
      read->expr->local = stmt->local;
      read->expr->is_last_use = false;
    }
  }

  return stmt;
}

static jz_stmt*
jz_check_assignment(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* name = jz_node_ident(node);
  jz_local* local = jz_find_local(checker, name);
  jz_global* global = local ? NULL : jz_find_global(checker, name);
  if (global) {
    return jz_check_assign_global(checker, node, global);
  }

  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_ASSIGN_LOCAL, name);
  if (local) {
    if (local->is_captured) {
      jz_check_error(checker, name,
                     "The closure can't assign to `%s`, it only has a copy",
                     local->name);
    }
    stmt->local = local;
    stmt->value = jz_check_new_value(checker, node, local->type);
    local->is_assigned = true;
    return stmt;
  }

  if (jz_find_function(checker, name)) {
    jz_check_error(checker, name, "`%.*s` is a function, not a variable",
                   jz_ident_args(name));
  } else {
    jz_check_name_expr(checker, name); /* Reports what is wrong with it */
  }

  stmt->value = jz_check_expr(checker, jz_node_expression(node));
  return stmt;
}

static jz_stmt*
jz_check_return(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* token = jz_node_token(node);
  const jz_ast_node* value_node = jz_node_expression(node);
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_RETURN, token);
  if (value_node) {
    stmt->value = jz_check_expr(checker, value_node);
  }

  if (checker->closure) {
    const jz_type* type = value_node ? stmt->value->type : &jz_type_void;
    token = value_node ? jz_node_token(value_node) : token;
    if (value_node && !jz_check_has_value(checker, token, stmt->value)) {
      type = &jz_type_error;
    }
    jz_check_closure_result(checker, token, type);
  } else if (!checker->result) {
    jz_check_error(checker, token, "`return` needs a function around it");
  } else if (checker->result->kind == JZ_TYPE_VOID) {
    if (value_node) {
      jz_check_error(checker, jz_node_token(value_node),
                     "The function has no return type");
    }
  } else if (!value_node) {
    char text[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, token, "The function must return %s",
                   jz_type_format(checker->result, text, sizeof(text)));
  } else {
    jz_check_assignable(checker, jz_node_token(value_node), stmt->value->type,
                        checker->result, "The returned value");
  }

  return stmt;
}

static jz_stmt*
jz_check_block(jz_checker* checker, const jz_ast_node* node)
{
  jz_scope scope = {.parent = checker->scope};
  checker->scope = &scope;
  jz_stmt* body = jz_check_statements(checker, node);
  checker->scope = scope.parent;
  return body;
}

static jz_expr*
jz_check_condition(jz_checker* checker, const jz_ast_node* node)
{
  jz_expr* condition = jz_check_expr(checker, node);
  jz_check_assignable(checker, jz_node_token(node), condition->type,
                      &jz_type_bool, "The condition");
  return condition;
}

static const jz_ast_node*
jz_node_condition(const jz_ast_node* node)
{
  jz_list_entry* entry = node->children.next;
  while (jz_node_of(entry)->kind == JZ_AST_NODE_TOKEN) {
    entry = entry->next;
  }

  return jz_node_of(entry);
}

static jz_stmt*
jz_check_if(jz_checker* checker, const jz_ast_node* node)
{
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_IF, jz_node_token(node));
  stmt->value = jz_check_condition(checker, jz_node_condition(node));
  stmt->body = jz_check_block(checker, jz_node_child(node, JZ_RULE_BLOCK));

  const jz_ast_node* otherwise = jz_node_child(node, JZ_RULE_ELSE);
  if (otherwise) {
    const jz_ast_node* branch = jz_node_expression(otherwise);
    stmt->otherwise = branch->rule == JZ_RULE_IF
                      ? jz_check_if(checker, branch)
                      : jz_check_block(checker, branch);
  }

  return stmt;
}

static jz_stmt*
jz_check_while(jz_checker* checker, const jz_ast_node* node)
{
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_WHILE, jz_node_token(node));
  stmt->value = jz_check_condition(checker, jz_node_condition(node));
  ++checker->loop_depth;
  stmt->body = jz_check_block(checker, jz_node_child(node, JZ_RULE_BLOCK));
  --checker->loop_depth;
  return stmt;
}

static jz_stmt*
jz_check_for(jz_checker* checker, const jz_ast_node* node)
{
  const jz_ast_node* items_node = jz_node_condition(node);
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_FOR, jz_node_token(node));
  stmt->value = jz_check_expr(checker, items_node);

  const jz_type* element = &jz_type_error;
  const jz_type* type = stmt->value->type;
  if (type->kind == JZ_TYPE_ARRAY && jz_type_is_known(type)) {
    element = type->element;
  } else if (type->kind != JZ_TYPE_ERROR) {
    char text[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, jz_node_token(items_node),
                   "`for` needs an array, not %s",
                   jz_type_format(type, text, sizeof(text)));
  }

  jz_scope scope = {.parent = checker->scope};
  checker->scope = &scope;
  stmt->local = jz_check_declare_local(checker, jz_node_ident(node), element);
  ++checker->loop_depth;
  stmt->body = jz_check_block(checker, jz_node_child(node, JZ_RULE_BLOCK));
  --checker->loop_depth;
  checker->scope = scope.parent;
  return stmt;
}

static jz_stmt*
jz_check_statement(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* token = jz_node_token(node);

  switch (node->rule) {
    case JZ_RULE_LET:
      return jz_check_let(checker, node);
    case JZ_RULE_ASSIGNMENT:
      return jz_check_assignment(checker, node);
    case JZ_RULE_RETURN:
      return jz_check_return(checker, node);
    case JZ_RULE_IF:
      return jz_check_if(checker, node);
    case JZ_RULE_WHILE:
      return jz_check_while(checker, node);
    case JZ_RULE_FOR:
      return jz_check_for(checker, node);
    case JZ_RULE_BREAK:
    case JZ_RULE_CONTINUE:
      if (checker->loop_depth == 0) {
        jz_check_error(checker, token, "`%s` needs a loop around it",
                       jz_token_keyword_spelling(token->keyword));
      }
      return jz_stmt_new(checker,
                         node->rule == JZ_RULE_BREAK ? JZ_STMT_BREAK
                                                     : JZ_STMT_CONTINUE,
                         token);
    default: {
      jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_EXPRESSION, token);
      stmt->value = jz_check_expr(checker, jz_node_expression(node));
      return stmt;
    }
  }
}

static jz_stmt*
jz_check_statements(jz_checker* checker, const jz_ast_node* node)
{
  jz_stmt* first = NULL;
  jz_stmt** last = &first;

  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    if (jz_node_is(jz_node_of(entry), JZ_RULE_STATEMENT)) {
      *last = jz_check_statement(checker, jz_node_first(jz_node_of(entry)));
      last = &(*last)->next;
    }
  }

  return first;
}

static bool
jz_has_break(const jz_stmt* stmt)
{
  for (; stmt; stmt = stmt->next) {
    if (stmt->kind == JZ_STMT_BREAK
        || (stmt->kind == JZ_STMT_IF
            && (jz_has_break(stmt->body) || jz_has_break(stmt->otherwise)))) {
      return true;
    }
  }

  return false;
}

static bool
jz_always_returns(const jz_stmt* stmt)
{
  for (; stmt; stmt = stmt->next) {
    switch (stmt->kind) {
      case JZ_STMT_RETURN:
        return true;
      case JZ_STMT_IF:
        if (jz_always_returns(stmt->body)
            && jz_always_returns(stmt->otherwise)) {
          return true;
        }
        break;
      case JZ_STMT_WHILE:
        if (stmt->value->kind == JZ_EXPR_BOOL && stmt->value->boolean
            && !jz_has_break(stmt->body)) {
          return true;
        }
        break;
      default:
        break;
    }
  }

  return false;
}

static void
jz_check_type_name(jz_checker* checker, const jz_token* name)
{
  if (jz_is_builtin_type(name) || jz_find_struct(checker, name)
      || jz_find_enum(checker, name) || jz_find_trait(checker, name)) {
    jz_check_error(checker, name, "The type `%.*s` is already declared",
                   jz_ident_args(name));
  }
}

static void
jz_check_declare_struct(jz_checker* checker,
                        const jz_ast_node* node,
                        bool external)
{
  const jz_token* name = jz_node_ident(node);
  jz_check_type_name(checker, name);

  jz_struct_info* info = jz_check_new_static(checker, jz_struct_info, 1);
  info->name = jz_check_name(checker, name);
  info->external = external;
  info->index = checker->program->struct_count++;

  jz_struct_decl* decl = jz_check_new(checker, jz_struct_decl, 1);
  decl->info = info;
  decl->node = node;
  decl->type = jz_check_require(checker, jz_type_struct(checker->types, info));
  *checker->last_struct = decl;
  checker->last_struct = &decl->next;
}

static const jz_type*
jz_check_add_enum(jz_checker* checker, jz_enum_info* info)
{
  jz_enum_decl* decl = jz_check_new(checker, jz_enum_decl, 1);
  decl->info = info;
  decl->type = jz_check_require(checker, jz_type_enum(checker->types, info));
  decl->next = checker->enums;
  checker->enums = decl;
  return decl->type;
}

static void
jz_check_declare_enum(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* name = jz_node_ident(node);
  jz_check_type_name(checker, name);

  size_t count = 0;
  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    count += jz_node_is_ident(jz_node_of(entry));
  }

  jz_enum_info* info = jz_check_new_static(checker, jz_enum_info, 1);
  info->name = jz_check_name(checker, name);
  info->members = jz_check_new_static(checker, jz_enum_member, count);
  jz_list_for_each(entry, &node->children) {
    const jz_ast_node* child = jz_node_of(entry);
    if (!jz_node_is_ident(child) || child->token == name) {
      continue;
    }

    for (size_t i = 0; i < info->member_count; ++i) {
      if (jz_ident_is(child->token, info->members[i].name)) {
        jz_check_error(checker, child->token, "`%s` is already declared",
                       info->members[i].name);
      }
    }
    info->members[info->member_count++] = (jz_enum_member){
      .info = info,
      .name = jz_check_name(checker, child->token),
    };
  }

  jz_check_add_enum(checker, info);
}

static void
jz_check_declare_trait(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* name = jz_node_ident(node);
  jz_check_type_name(checker, name);

  jz_trait_decl* decl = jz_check_new(checker, jz_trait_decl, 1);
  decl->name = jz_check_name(checker, name);
  decl->node = node;
  decl->next = checker->traits;
  checker->traits = decl;
}

static jz_hir_function*
jz_check_add_function(jz_checker* checker,
                      const char* name,
                      const jz_token* token)
{
  jz_hir_function* function = jz_check_new(checker, jz_hir_function, 1);
  function->name = name;
  function->file = token->file;
  function->line = (uint32_t)token->line;
  function->index = checker->function_count++;
  function->next = checker->functions;
  checker->functions = function;
  return function;
}

static void
jz_check_add_body(jz_checker* checker,
                  jz_hir_function* function,
                  const jz_ast_node* body,
                  const jz_type* self,
                  bool is_default)
{
  jz_pending_body* pending = jz_check_new(checker, jz_pending_body, 1);
  pending->function = function;
  pending->body = body;
  pending->self = self;
  pending->is_default = is_default;
  *checker->last_body = pending;
  checker->last_body = &pending->next;
}

static void
jz_check_fields(jz_checker* checker, jz_struct_decl* decl)
{
  size_t count = jz_node_count(decl->node, JZ_RULE_FIELD);
  if (count > JZ_MAX_FIELDS) {
    jz_check_error(checker, jz_node_ident(decl->node),
                   "A struct can have at most %d fields", JZ_MAX_FIELDS);
  }

  jz_struct_info* info = decl->info;
  info->field_names = jz_check_new_static(checker, const char*, count);
  info->field_types = jz_check_new_static(checker, const jz_type*, count);
  decl->defaults = jz_check_new(checker, const jz_ast_node*, count);
  decl->default_functions = jz_check_new(checker, jz_hir_function*, count);

  jz_list_entry* entry;
  jz_list_for_each(entry, &decl->node->children) {
    const jz_ast_node* node = jz_node_of(entry);
    if (!jz_node_is(node, JZ_RULE_FIELD)) {
      continue;
    }

    const jz_token* name = jz_node_ident(node);
    size_t i;
    if (jz_find_field(info, name, &i)) {
      jz_check_error(checker, name, "The field `%.*s` is already declared",
                     jz_ident_args(name));
    }

    i = info->field_count;
    const jz_ast_node* annotation =
      jz_node_child(node, JZ_RULE_TYPE_ANNOTATION);
    const jz_type* type =
      jz_check_type(checker, jz_node_child(annotation, JZ_RULE_TYPE));
    info->field_names[i] = jz_check_name(checker, name);
    info->field_types[i] = type;
    ++info->field_count;

    const jz_ast_node* value = jz_node_child(node, JZ_RULE_FIELD_DEFAULT);
    if (!value) {
      continue;
    }

    value = jz_node_expression(value);
    decl->defaults[i] = value;

    /* Literals are inlined, but one body still checks their type */
    jz_hir_function* function;
    if (jz_is_literal_default(value)) {
      function = jz_check_new(checker, jz_hir_function, 1);
    } else {
      const char* full_name =
        jz_check_join_name(checker, info->name, info->field_names[i]);
      function = jz_check_add_function(checker, full_name, name);
      decl->default_functions[i] = function;
    }
    function->type = jz_check_require(
      checker, jz_type_function(checker->types, NULL, 0, type));
    jz_check_add_body(checker, function, value, NULL, true);
  }
}

/* Returns the types, and fills in the parameters unless they are NULL */
static const jz_type**
jz_check_params(jz_checker* checker,
                const jz_ast_node* node,
                const jz_type* self,
                bool external,
                jz_local* params)
{
  size_t count = jz_node_count(node, JZ_RULE_PARAM) + (self ? 1 : 0);
  const jz_type** types = jz_check_new(checker, const jz_type*, count);
  size_t i = 0;
  if (self) {
    types[i] = self;
    if (params) {
      params[i] = (jz_local){.name = "self", .type = self};
    }
    ++i;
  }

  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    const jz_ast_node* param = jz_node_of(entry);
    if (!jz_node_is(param, JZ_RULE_PARAM)) {
      continue;
    }

    const jz_ast_node* annotation =
      jz_node_child(param, JZ_RULE_TYPE_ANNOTATION);
    checker->allows_any = external;
    types[i] = jz_check_type(checker, jz_node_child(annotation, JZ_RULE_TYPE));
    checker->allows_any = false;
    if (params) {
      const jz_token* name = jz_node_ident(param);
      for (size_t j = 0; j < i; ++j) {
        if (jz_ident_is(name, params[j].name)) {
          jz_check_error(checker, name,
                         "The parameter `%s` is already declared",
                         params[j].name);
        }
      }
      params[i] = (jz_local){
        .name = jz_check_name(checker, name),
        .type = types[i],
      };
    }
    ++i;
  }

  return types;
}

static const jz_type*
jz_check_signature(jz_checker* checker,
                   const jz_ast_node* node,
                   const jz_type* self,
                   bool external,
                   jz_local* params)
{
  size_t count = jz_node_count(node, JZ_RULE_PARAM) + (self ? 1 : 0);
  const jz_type** types =
    jz_check_params(checker, node, self, external, params);
  const jz_type* result = jz_check_return_type(checker, node);
  return jz_check_require(
    checker, jz_type_function(checker->types, types, count, result));
}

static jz_hir_function*
jz_check_declare_function(jz_checker* checker,
                          const jz_ast_node* node,
                          const char* name,
                          const jz_type* self)
{
  const jz_ast_node* signature = jz_node_child(node, JZ_RULE_SIGNATURE);
  size_t count = jz_node_count(signature, JZ_RULE_PARAM) + (self ? 1 : 0);
  jz_local* params = jz_check_new(checker, jz_local, count);
  bool external = node->rule == JZ_RULE_EXTERNAL_FUNCTION;
  const jz_type* type =
    jz_check_signature(checker, signature, self, external, params);

  jz_hir_function* function =
    jz_check_add_function(checker, name, jz_node_ident(signature));
  function->type = type;
  function->params = params;
  function->param_count = count;
  function->external = external;
  if (!external) {
    jz_check_add_body(checker, function, jz_node_child(node, JZ_RULE_BLOCK),
                      self, false);
  }

  return function;
}

static const jz_ast_node*
jz_find_signature(const jz_ast_node* parent,
                  jz_rule_name rule,
                  const char* name)
{
  jz_list_entry* entry;
  jz_list_for_each(entry, &parent->children) {
    const jz_ast_node* node = jz_node_of(entry);
    if (jz_node_is(node, rule)) {
      const jz_ast_node* signature = jz_node_child(node, JZ_RULE_SIGNATURE);
      if (jz_ident_is(jz_node_ident(signature), name)) {
        return signature;
      }
    }
  }

  return NULL;
}

static void
jz_check_trait_impl(jz_checker* checker,
                    const jz_struct_decl* decl,
                    const jz_ast_node* impl,
                    const jz_token* name)
{
  const jz_trait_decl* trait = jz_find_trait(checker, name);
  if (!trait) {
    jz_check_error(checker, name, "Unknown trait `%.*s`", jz_ident_args(name));
    return;
  }

  jz_list_entry* entry;
  jz_list_for_each(entry, &trait->node->children) {
    const jz_ast_node* node = jz_node_of(entry);
    if (!jz_node_is(node, JZ_RULE_TRAIT_METHOD)) {
      continue;
    }

    const jz_ast_node* signature = jz_node_child(node, JZ_RULE_SIGNATURE);
    const jz_token* wanted = jz_node_ident(signature);
    const jz_method* method = jz_find_method(decl, wanted);
    if (!method || method->impl != impl) {
      jz_check_error(checker, name, "`%s` doesn't implement `%.*s` of `%s`",
                     decl->info->name, jz_ident_args(wanted), trait->name);
      continue;
    }

    const jz_type* type =
      jz_check_signature(checker, signature, decl->type, false, NULL);
    if (type != method->function->type) {
      jz_check_error(checker, name,
                     "The signature of `%s` doesn't match the trait `%s`",
                     method->function->name, trait->name);
    }
  }

  for (const jz_method* method = decl->methods; method;
       method = method->next) {
    if (method->impl == impl
        && !jz_find_signature(trait->node, JZ_RULE_TRAIT_METHOD,
                              method->name)) {
      jz_check_error(checker, name, "The trait `%s` has no method `%s`",
                     trait->name, method->name);
    }
  }
}

static void
jz_check_impl(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* name = jz_node_ident(node);
  const jz_token* trait = NULL;
  jz_struct_decl* decl = jz_find_struct(checker, name);
  if (!decl) {
    jz_check_error(checker, name, "Unknown struct `%.*s`", jz_ident_args(name));
    return;
  }

  checker->self = decl->type;

  jz_list_entry* entry;
  jz_list_for_each(entry, &node->children) {
    const jz_ast_node* child = jz_node_of(entry);
    if (jz_node_is_ident(child)) {
      trait = child->token != name ? child->token : trait;
      continue;
    }
    if (child->kind == JZ_AST_NODE_TOKEN) {
      continue;
    }

    const jz_token* method_name =
      jz_node_ident(jz_node_child(child, JZ_RULE_SIGNATURE));
    size_t field;
    if (jz_find_method(decl, method_name)
        || jz_find_field(decl->info, method_name, &field)) {
      jz_check_error(checker, method_name, "`%s` already has a member `%.*s`",
                     decl->info->name, jz_ident_args(method_name));
    }

    jz_method* method = jz_check_new(checker, jz_method, 1);
    method->name = jz_check_name(checker, method_name);
    method->impl = node;
    method->function = jz_check_declare_function(
      checker, child,
      jz_check_join_name(checker, decl->info->name, method->name),
      decl->type);
    method->next = decl->methods;
    decl->methods = method;
  }

  if (trait) {
    jz_check_trait_impl(checker, decl, node, trait);
  }

  checker->self = NULL;
}

static jz_hir_function*
jz_check_declare_builtin(jz_checker* checker,
                         const jz_token* token,
                         const char* name,
                         const jz_local* params,
                         size_t param_count,
                         const jz_type* result)
{
  const jz_type** types = jz_check_new(checker, const jz_type*, param_count);
  jz_hir_function* function = jz_check_add_function(checker, name, token);
  function->external = true;
  function->builtin = true;
  function->params = jz_check_new(checker, jz_local, param_count);
  function->param_count = param_count;
  for (size_t i = 0; i < param_count; ++i) {
    function->params[i] = params[i];
    types[i] = params[i].type;
  }

  function->type = jz_check_require(
    checker, jz_type_function(checker->types, types, param_count, result));
  return function;
}

static void
jz_check_declare_builtins(jz_checker* checker, const jz_token* token)
{
  const jz_local value = {.name = "value", .type = &jz_type_any};
  jz_check_declare_builtin(checker, token, "print", &value, 1, &jz_type_void);
  jz_check_declare_builtin(checker, token, "println", &value, 1,
                           &jz_type_void);

  jz_enum_info* info = jz_check_new_static(checker, jz_enum_info, 1);
  info->name = "JsonIndent";
  info->members = jz_check_new_static(checker, jz_enum_member, 2);
  info->members[info->member_count++] = (jz_enum_member){info, "TwoSpaces"};
  info->members[info->member_count++] = (jz_enum_member){info, "FourSpaces"};
  const jz_type* indent = jz_check_add_enum(checker, info);

  /* No name in a script has a dot, so only method calls can find it */
  const jz_local params[] = {
    {.name = "self", .type = &jz_type_any},
    {
      .name = "indent",
      .type = jz_check_require(checker,
                               jz_type_optional(checker->types, indent)),
    },
  };
  checker->to_json = jz_check_declare_builtin(
    checker, token, "any.toJson", params, 2, &jz_type_string);
  checker->to_string = jz_check_declare_builtin(
    checker, token, "any.toString", params, 1, &jz_type_string);
}

static void
jz_check_body(jz_checker* checker, const jz_pending_body* pending)
{
  jz_hir_function* function = pending->function;
  const jz_type* result = function->type->function.result;
  jz_scope scope = {0};
  checker->scope = &scope;
  checker->self = pending->self;
  checker->result = result;

  if (pending->is_default) {
    const jz_token* token = jz_node_token(pending->body);
    jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_RETURN, token);
    stmt->value = jz_check_expr(checker, pending->body);
    jz_check_assignable(checker, token, stmt->value->type, result,
                        "The default");
    function->body = stmt;
  } else {
    for (size_t i = 0; i < function->param_count; ++i) {
      jz_check_bind(checker, &scope, &function->params[i]);
    }

    function->body = jz_check_statements(checker, pending->body);
    if (result->kind != JZ_TYPE_VOID && !jz_always_returns(function->body)) {
      const jz_ast_node* end = jz_node_of(pending->body->children.prev);
      jz_check_error(checker, end->token,
                     "`%s` must return a value on every path", function->name);
    }
  }

  checker->scope = NULL;
  checker->self = NULL;
  checker->result = NULL;
}

static jz_hir_function*
jz_check_reverse_functions(jz_hir_function* function)
{
  jz_hir_function* reversed = NULL;
  while (function) {
    jz_hir_function* next = function->next;
    function->next = reversed;
    reversed = function;
    function = next;
  }

  return reversed;
}

static void
jz_check_declare_types(jz_checker* checker, const jz_ast_node* root)
{
  jz_list_entry* entry;
  jz_list_for_each(entry, &root->children) {
    if (!jz_node_is(jz_node_of(entry), JZ_RULE_DECLARATION)) {
      continue;
    }

    const jz_ast_node* node = jz_node_first(jz_node_of(entry));
    switch (node->rule) {
      case JZ_RULE_STRUCT:
      case JZ_RULE_EXTERNAL_STRUCT:
        jz_check_declare_struct(checker, node,
                                node->rule == JZ_RULE_EXTERNAL_STRUCT);
        break;
      case JZ_RULE_ENUM:
        jz_check_declare_enum(checker, node);
        break;
      case JZ_RULE_TRAIT:
        jz_check_declare_trait(checker, node);
        break;
      default:
        break;
    }
  }
}

static void
jz_check_declare_functions(jz_checker* checker, const jz_ast_node* root)
{
  jz_list_entry* entry;
  jz_list_for_each(entry, &root->children) {
    if (!jz_node_is(jz_node_of(entry), JZ_RULE_DECLARATION)) {
      continue;
    }

    const jz_ast_node* node = jz_node_first(jz_node_of(entry));
    if (node->rule == JZ_RULE_IMPL) {
      jz_check_impl(checker, node);
    } else if (node->rule == JZ_RULE_FUNCTION
               || node->rule == JZ_RULE_EXTERNAL_FUNCTION) {
      const jz_token* name =
        jz_node_ident(jz_node_child(node, JZ_RULE_SIGNATURE));
      const jz_hir_function* other = jz_find_function(checker, name);
      if (other && !other->builtin) {
        jz_check_error(checker, name, "The function `%s` is already declared",
                       other->name);
      }
      jz_check_declare_function(checker, node, jz_check_name(checker, name),
                                NULL);
    }
  }
}

/* The statements outside of functions become a function of their own */
static jz_hir_function*
jz_check_module(jz_checker* checker, const jz_module* module)
{
  const char* name = "<main>";
  if (module->name) {
    size_t size = strlen(module->name) + 3;
    char* text = jz_check_new_static(checker, char, size);
    snprintf(text, size, "<%s>", module->name);
    name = text;
  }

  jz_hir_function* function =
    jz_check_add_function(checker, name, jz_node_token(module->root));
  function->type = jz_check_require(
    checker, jz_type_function(checker->types, NULL, 0, &jz_type_void));
  function->body = jz_check_statements(checker, module->root);
  return function;
}

static jz_stmt*
jz_check_call_module(jz_checker* checker,
                     const jz_hir_function* function,
                     const jz_token* token)
{
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_EXPRESSION, token);
  stmt->value = jz_expr_new_call(checker, token, function, &jz_type_void);
  return stmt;
}

static void
jz_check_program(jz_checker* checker,
                 const jz_module* modules,
                 jz_hir_program* out)
{
  const jz_module* script = modules;
  while (script->next) {
    script = script->next;
  }

  const jz_token* start = jz_node_token(script->root);
  jz_check_declare_builtins(checker, start);

  for (const jz_module* module = modules; module; module = module->next) {
    jz_check_declare_types(checker, module->root);
  }

  jz_program* program = checker->program;
  program->structs =
    jz_check_new_static(checker, const jz_struct_info*, program->struct_count);
  for (jz_struct_decl* decl = checker->structs; decl; decl = decl->next) {
    program->structs[decl->info->index] = decl->info;
    jz_check_fields(checker, decl);
  }

  for (const jz_module* module = modules; module; module = module->next) {
    jz_check_declare_functions(checker, module->root);
  }

  /* Functions can use the globals, so the types of those come first */
  jz_stmt* calls = NULL;
  jz_stmt** last_call = &calls;
  for (const jz_module* module = modules; module != script;
       module = module->next) {
    const jz_hir_function* function = jz_check_module(checker, module);
    if (function->body) {
      *last_call = jz_check_call_module(checker, function, start);
      last_call = &(*last_call)->next;
    }
  }

  jz_hir_function* main = jz_check_module(checker, script);
  *last_call = main->body;
  main->body = calls;

  for (const jz_pending_body* body = checker->bodies; body; body = body->next) {
    jz_check_body(checker, body);
  }

  program->global_count = checker->global_count;
  program->global_names =
    jz_check_new_static(checker, const char*, checker->global_count);
  for (const jz_global* global = checker->globals; global;
       global = global->next) {
    program->global_names[global->index] = global->name;
  }

  out->functions = jz_check_reverse_functions(checker->functions);
  out->function_count = checker->function_count;
  out->main = main;
}

bool
jz_check(jz_arena* arena,
         const jz_module* modules,
         jz_program* program,
         jz_hir_program* out)
{
  program->types.arena = &program->arena;

  jz_checker checker = {
    .arena = arena,
    .program = program,
    .types = &program->types,
  };
  checker.last_body = &checker.bodies;
  checker.last_struct = &checker.structs;

  if (setjmp(checker.out_of_memory)) {
    jz_log(JZ_LOG_ERR, "Out of memory while checking types");
    return false;
  }

  jz_check_program(&checker, modules, out);
  return checker.error_count == 0;
}
