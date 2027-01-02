#include "jz_check.h"

#include "jz_token.h"
#include "jz_utf8.h"
#include "jz_util.h"
#include "jz_value.h"

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define JZ_MAX_FIELDS    256
#define JZ_TYPE_TEXT_MAX 128

/* The registers of an inline struct. Copies of larger ones cost too much */
#define JZ_INLINE_MAX 4

/* The same for a struct that the compiler keeps in them for a while */
#define JZ_SPREAD_MAX 32

/* Functions that call themselves with new types would never end otherwise */
#define JZ_MAX_COPIES    1000
#define JZ_MAX_TYPE_TEXT ((size_t)1 << 14)

typedef struct jz_method
{
  jz_name name;
  jz_hir_function* function;
  const jz_ast_node* impl;
  struct jz_method* next;
} jz_method;

typedef struct jz_trait_decl
{
  const char* name;
  const jz_module* module;
  const jz_ast_node* node;
} jz_trait_decl;

/* A trait that a struct implements, or that a type parameter needs */
typedef struct jz_bound
{
  const jz_trait_decl* trait;
  jz_method* methods; /* Only for type parameters, which are their Self */
  struct jz_bound* next;
} jz_bound;

/* Empty for a field without one */
typedef struct
{
  const jz_ast_node* value;
  jz_hir_function* function; /* NULL for literals */
  jz_hir_function* body;     /* Also for literals, which don't need it */
  bool is_listed;            /* Whether the program has the body */
} jz_field_default;

typedef struct jz_struct_decl
{
  jz_struct_info* info;
  const jz_type* type;
  const jz_module* module;
  const jz_ast_node* node;
  jz_field_default* defaults; /* One for each field */
  bool is_decoded;            /* Something makes it from JSON */
  jz_method* methods;
  jz_bound* traits;
  struct jz_struct_decl* next;
} jz_struct_decl;

typedef struct jz_enum_decl
{
  jz_enum_info* info;
  size_t index; /* In the program */
  const jz_type* type;        /* With its parameters if it is generic */
  struct jz_generic* generic; /* Only for the parameters, or NULL */
  bool is_decoded;            /* Something makes it from JSON */
  const jz_module* module;
  const jz_ast_node* node;
  jz_hir_function** constructors; /* NULL for members without values */
  struct jz_enum_decl* next;
} jz_enum_decl;

typedef enum
{
  JZ_SYMBOL_STRUCT,
  JZ_SYMBOL_ENUM,
  JZ_SYMBOL_TRAIT,
  JZ_SYMBOL_GLOBAL,
  JZ_SYMBOL_FUNCTION,
} jz_symbol_kind;

typedef enum
{
  JZ_SPACE_TYPES,
  JZ_SPACE_VALUES,
} jz_space;

typedef struct jz_symbol
{
  jz_symbol_kind kind;
  const jz_module* module;
  bool is_exported;
  jz_id name;
  union
  {
    jz_struct_decl* structure;
    jz_enum_decl* enumeration;
    jz_trait_decl* trait;
    jz_variable* global;
    jz_hir_function* function;
  };
  struct jz_symbol* next;
} jz_symbol;

typedef struct
{
  const jz_package* package; /* NULL for a name without one */
  const jz_token* prefix;    /* What the file calls the package, or NULL */
  const jz_token* name;
} jz_path;

/*
 * A variable, or a field of one, that can't be null at some point of a
 * function, although its type says that it can. Structs never change, so this
 * is true until the variable is assigned. The lists share their ends, so they
 * never change either.
 */
typedef struct jz_fact
{
  const jz_expr* place;
  const struct jz_fact* next;
} jz_fact;

typedef struct
{
  const jz_fact* facts;
  bool is_dead; /* The code after `return`, `break` or `continue` */
} jz_state;

/* What is known after a condition */
typedef struct
{
  jz_state yes;
  jz_state no;
} jz_outcome;

/* Names in the syntax tree */
typedef struct jz_name_node
{
  const jz_token* token;
  const struct jz_name_node* next;
} jz_name_node;

/* The type of something that can't be null where a generic function uses it */
typedef struct jz_narrowed
{
  const jz_token* token;
  const jz_type* type;
  struct jz_narrowed* next;
} jz_narrowed;

/* A call of a generic function inside of another one */
typedef struct jz_generic_call
{
  const jz_token* token;
  struct jz_generic* generic;
  jz_type_list types; /* With the parameters of the function around it */
  struct jz_generic_call* next;
} jz_generic_call;

/* A generic function for certain types, which is an ordinary function */
typedef struct jz_copy
{
  jz_type_list types;
  jz_hir_function* function;
  struct jz_copy* next;
} jz_copy;

/*
 * A generic function. Enums have one for their parameters, but no copies.
 *
 * The body is checked once with the parameters as types of which only the
 * traits are known. Copies are checked again with real types, but the calls and
 * the variables inside keep the types that were found the first time. So only
 * the first check can find errors.
 */
typedef struct jz_generic
{
  jz_hir_function* pattern; /* The parameters are part of its type */
  jz_type_list params;
  jz_bound** bounds; /* A list for each parameter */
  const jz_token* token;
  const jz_module* module;
  const jz_ast_node* body; /* NULL for external functions */
  const jz_type* self;
  jz_generic_call* calls;
  jz_narrowed* narrowed;
  jz_copy* copies;
  size_t copy_count;
  bool has_errors;
  struct jz_generic* next;
} jz_generic;

typedef struct jz_pending_body
{
  jz_hir_function* function;
  const jz_module* module;
  const jz_ast_node* body;
  const jz_type* self;
  bool is_default;
  jz_generic* generic; /* NULL for other functions */
  jz_type_list types;
  struct jz_pending_body* next;
} jz_pending_body;

typedef struct jz_binding
{
  jz_variable* local;
  struct jz_binding* next;
} jz_binding;

typedef struct jz_capture
{
  jz_variable* source; /* In the code around the closure */
  jz_variable* local;
  struct jz_capture* next;
} jz_capture;

/* A closure whose body is being checked */
typedef struct jz_closure
{
  struct jz_closure* parent;
  const jz_fact* facts; /* Where the closure is created */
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
  const jz_variable* global;
  jz_global_read* reads; /* Of that global */
} jz_global_assignment;

typedef struct
{
  jz_arena* arena;
  jz_names* names;
  jz_program* program;
  jz_type_table* types_table;
  jmp_buf out_of_memory;
  jz_reporter* reporter;
  size_t error_count;

  jz_symbol* symbols;
  jz_struct_decl* structs;
  jz_enum_decl* enums;
  size_t global_count;
  jz_hir_function* functions;
  size_t function_count;
  jz_generic* generics;
  jz_generic** last_generic;
  jz_symbol* builtins;
  jz_symbol* any_methods;
  jz_symbol* array_methods;
  jz_symbol* string_methods;
  jz_symbol* dict_methods;
  jz_bound* number_bound; /* What int and float have, NULL without `math` */
  jz_pending_body* bodies;
  jz_pending_body** last_body;
  jz_struct_decl** last_struct;
  jz_enum_decl** last_enum;

  const jz_module* module;   /* The file that names are looked up for */
  const jz_token* ambiguous; /* The last name with this error */
  bool is_exported;          /* The current declaration has `export` */
  const jz_type* self;
  const jz_type* result;
  jz_closure* closure;              /* NULL outside of closures */
  jz_scope* scope;                  /* NULL where let declares globals */
  jz_global_assignment* assignment; /* NULL outside of its value */
  jz_match* matches;                /* Of the function being checked */
  int loop_depth;
  jz_state state;
  jz_state* loop_exit; /* After the loop, joined from each `break` */

  jz_generic* generic; /* The function being checked, if it is generic */
  jz_type_list types;  /* What its parameters stand for */
  bool is_pattern;     /* They stand for themselves */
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

static jz_type_list
jz_check_new_types(jz_checker* checker, size_t count)
{
  const jz_type** items = jz_check_new(checker, const jz_type*, count);
  return (jz_type_list){items, count};
}

static jz_name
jz_check_name(jz_checker* checker, const jz_token* token)
{
  char* text = jz_check_new_static(checker, char, token->ident.length + 1);
  memcpy(text, token->ident.start, token->ident.length);
  return (jz_name){text, token->ident.id};
}

static const char*
jz_check_join_name(jz_checker* checker, const char* owner, const char* name);

static void
jz_check_error(jz_checker* checker, const jz_token* token, const char* fmt, ...);

/* For names that aren't in the files. The text has to outlive the checker */
static jz_name
jz_check_new_name(jz_checker* checker, const jz_token* token, const char* text)
{
  jz_name name = {text, jz_id_of(text)};
  size_t length = strlen(text);
  const jz_known_name* other;
  if (!jz_names_add(checker->names, text, length, name.id, &other)) {
    jz_check_require(checker, NULL);
  }
  if (other) {
    jz_check_error(checker, token, JZ_NAMES_CLASH, (int)other->length,
                   other->text, (int)length, text);
  }
  return name;
}

static jz_name
jz_check_full_name(jz_checker* checker, const jz_token* token)
{
  jz_name name = jz_check_name(checker, token);
  const char* package = checker->module->package->name.text;
  return package
         ? jz_check_new_name(checker, token,
                             jz_check_join_name(checker, package, name.text))
         : name;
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
        node = node->children.first;
        break;
      case JZ_AST_NODE_BINARY:
        return node->binary.op;
      case JZ_AST_NODE_UNARY:
        return node->unary.op;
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

  jz_report_mistake(checker->reporter, token->file, token->line, token->column,
                    "%s", message);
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
  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (jz_node_is(child, rule)) {
      return child;
    }
  }

  return NULL;
}

static size_t
jz_node_count(const jz_ast_node* node, jz_rule_name rule)
{
  size_t count = 0;
  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    count += jz_node_is(child, rule);
  }

  return count;
}

static const jz_token*
jz_node_ident(const jz_ast_node* node)
{
  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (jz_node_is_ident(child)) {
      return child->token;
    }
  }

  return NULL;
}

/* The last child that is not a token, which is where rules keep expressions */
static const jz_ast_node*
jz_node_expression(const jz_ast_node* node)
{
  const jz_ast_node* found = NULL;
  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (child->kind != JZ_AST_NODE_TOKEN) {
      found = child;
    }
  }

  return found;
}

static inline const jz_ast_node*
jz_node_first(const jz_ast_node* node)
{
  return node->children.first;
}

/* Skips `export`, and remembers it for the names that are declared next */
static const jz_ast_node*
jz_check_open_declaration(jz_checker* checker, const jz_ast_node* node)
{
  node = jz_node_first(node);
  checker->is_exported = node->rule == JZ_RULE_EXPORT;
  return checker->is_exported ? jz_node_expression(node) : node;
}

#define jz_ident_args(token) (int)(token)->ident.length, (token)->ident.start

static inline bool
jz_symbol_is_in(const jz_symbol* symbol, jz_space space)
{
  bool is_value = symbol->kind == JZ_SYMBOL_GLOBAL
               || symbol->kind == JZ_SYMBOL_FUNCTION;
  return is_value == (space == JZ_SPACE_VALUES);
}

/*
 * Files of a package know each other. Others have to import the file, or one of
 * the same package that does.
 */
static bool
jz_is_visible(const jz_checker* checker, const jz_module* module)
{
  if (module->package == checker->module->package) {
    return true;
  }

  const jz_module_list* visible = checker->module->visible;
  while (visible && visible->module != module) {
    visible = visible->next;
  }
  return visible != NULL;
}

/* The current file comes before the other ones of the same package */
static const jz_symbol*
jz_find_symbol_in(const jz_checker* checker,
                  const jz_package* package,
                  jz_space space,
                  const jz_token* name)
{
  const jz_symbol* found = NULL;
  const jz_symbol* symbol = checker->symbols;
  for (; symbol; symbol = symbol->next) {
    if (symbol->module->package != package || !jz_symbol_is_in(symbol, space)
        || name->ident.id != symbol->name
        || !jz_is_visible(checker, symbol->module)) {
      continue;
    }
    if (symbol->module == checker->module) {
      return symbol;
    }
    found = symbol->is_exported ? symbol : found;
  }

  return found;
}

/* Private names of different files don't get in the way of each other */
static bool
jz_is_declared(const jz_checker* checker,
               jz_space space,
               const jz_token* name)
{
  const jz_symbol* symbol =
    jz_find_symbol_in(checker, checker->module->package, space, name);
  return symbol
      && (symbol->module == checker->module || checker->is_exported);
}

static const jz_symbol*
jz_find_own_symbol(const jz_checker* checker,
                   jz_space space,
                   const jz_token* name)
{
  return jz_find_symbol_in(checker, checker->module->package, space, name);
}

static const jz_package*
jz_find_package(const jz_checker* checker, const jz_token* name)
{
  const jz_package* package = checker->module->package;
  if (package->name.id == name->ident.id) {
    return package;
  }

  const jz_import* import = checker->module->imports;
  for (; import; import = import->next) {
    if (import->name.id == name->ident.id) {
      return import->module->package;
    }
  }

  return NULL;
}

/* What the file calls the package. Without a name, the text is NULL */
static const char*
jz_package_text(const jz_checker* checker, const jz_package* package)
{
  const jz_import* import = checker->module->imports;
  while (import && import->module->package != package) {
    import = import->next;
  }

  return import ? import->name.text : package->name.text;
}

static void
jz_check_ambiguous(jz_checker* checker,
                   const jz_token* name,
                   const jz_package* a,
                   const jz_package* b)
{
  if (checker->ambiguous == name) {
    return;
  }

  checker->ambiguous = name;
  if (a->name.id && b->name.id) {
    jz_check_error(checker, name,
                   "`%.*s` is ambiguous, write `%s.%.*s` or `%s.%.*s`",
                   jz_ident_args(name), jz_package_text(checker, a),
                   jz_ident_args(name), jz_package_text(checker, b),
                   jz_ident_args(name));
  } else {
    const char* package = jz_package_text(checker, a->name.id ? a : b);
    jz_check_error(checker, name,
                   "`%.*s` is ambiguous, write `%s.%.*s` or rename the one "
                   "without a package",
                   jz_ident_args(name), package, jz_ident_args(name));
  }
}

static const jz_symbol*
jz_find_builtin(const jz_symbol* symbol, const jz_token* name)
{
  while (symbol && symbol->name != name->ident.id) {
    symbol = symbol->next;
  }

  return symbol;
}

static void
jz_check_not_builtin(jz_checker* checker, const jz_token* name)
{
  if (jz_find_builtin(checker->builtins, name) || jz_ident_is(name, "cast")) {
    jz_check_error(checker, name, "`%.*s` is a builtin, use another name",
                   jz_ident_args(name));
  }
}

/* The package of the file itself hides what it imports */
static const jz_symbol*
jz_find_symbol(jz_checker* checker, jz_space space, jz_path path)
{
  if (path.package) {
    return jz_find_symbol_in(checker, path.package, space, path.name);
  }

  const jz_symbol* found = jz_find_own_symbol(checker, space, path.name);
  if (found) {
    return found;
  }

  const jz_import* import = checker->module->imports;
  for (; import; import = import->next) {
    const jz_symbol* symbol = jz_find_symbol_in(
      checker, import->module->package, space, path.name);
    if (found && symbol && found->module->package != symbol->module->package) {
      jz_check_ambiguous(checker, path.name, symbol->module->package,
                         found->module->package);
    }
    found = symbol ? symbol : found;
  }

  return found || space != JZ_SPACE_VALUES
         ? found
         : jz_find_builtin(checker->builtins, path.name);
}

static jz_symbol*
jz_check_add_symbol(jz_checker* checker,
                    jz_symbol_kind kind,
                    const jz_token* name)
{
  jz_symbol* symbol = jz_check_new(checker, jz_symbol, 1);
  symbol->kind = kind;
  symbol->module = checker->module;
  symbol->is_exported = checker->is_exported;
  symbol->name = name->ident.id;
  symbol->next = checker->symbols;
  checker->symbols = symbol;
  return symbol;
}

static jz_struct_decl*
jz_find_struct(jz_checker* checker, jz_path path)
{
  const jz_symbol* symbol = jz_find_symbol(checker, JZ_SPACE_TYPES, path);
  return symbol && symbol->kind == JZ_SYMBOL_STRUCT ? symbol->structure : NULL;
}

static jz_trait_decl*
jz_find_trait(jz_checker* checker, jz_path path)
{
  const jz_symbol* symbol = jz_find_symbol(checker, JZ_SPACE_TYPES, path);
  return symbol && symbol->kind == JZ_SYMBOL_TRAIT ? symbol->trait : NULL;
}

static jz_variable*
jz_find_global(jz_checker* checker, jz_path path)
{
  const jz_symbol* symbol = jz_find_symbol(checker, JZ_SPACE_VALUES, path);
  return symbol && symbol->kind == JZ_SYMBOL_GLOBAL ? symbol->global : NULL;
}

static jz_hir_function*
jz_find_function(jz_checker* checker, jz_path path)
{
  const jz_symbol* symbol = jz_find_symbol(checker, JZ_SPACE_VALUES, path);
  return symbol && symbol->kind == JZ_SYMBOL_FUNCTION ? symbol->function
                                                      : NULL;
}

static const jz_symbol*
jz_find_private(const jz_checker* checker, jz_path path)
{
  const jz_package* wanted =
    path.package ? path.package : checker->module->package;
  const jz_symbol* symbol = checker->symbols;
  for (; symbol; symbol = symbol->next) {
    if (symbol->is_exported || symbol->module == checker->module
        || path.name->ident.id != symbol->name) {
      continue;
    }

    const jz_package* package = symbol->module->package;
    if (package == wanted) {
      return symbol;
    }
    const jz_import* import = checker->module->imports;
    for (; import && !path.package; import = import->next) {
      if (import->module->package == package) {
        return symbol;
      }
    }
  }

  return NULL;
}

/* A file that has the name, in a package of which others are imported */
static const jz_module*
jz_find_missing_import(const jz_checker* checker, jz_path path)
{
  const jz_symbol* symbol = checker->symbols;
  for (; symbol; symbol = symbol->next) {
    const jz_module* module = symbol->module;
    if (!symbol->is_exported || path.name->ident.id != symbol->name
        || !module->name.id || jz_is_visible(checker, module)) {
      continue;
    }

    const jz_import* import = checker->module->imports;
    while (import
           && (import->module->package != module->package
               || (path.package && path.package != module->package))) {
      import = import->next;
    }
    if (import) {
      return module;
    }
  }

  return NULL;
}

static void
jz_check_unknown(jz_checker* checker, const char* what, jz_path path)
{
  const jz_token* name = path.name;
  const jz_symbol* hidden = jz_find_private(checker, path);
  if (hidden) {
    const char* file = hidden->module->file;
    jz_check_error(checker, name,
                   hidden->kind == JZ_SYMBOL_GLOBAL
                     ? "`%.*s` is a global variable of %s, other files can't "
                       "use it"
                     : "`%.*s` is private, %s doesn't `export` it",
                   jz_ident_args(name), file ? file : "the script");
    return;
  }

  const jz_module* missing = jz_find_missing_import(checker, path);
  if (missing) {
    jz_check_error(checker, name, "Unknown %s `%.*s`, it needs `import %s;`",
                   what, jz_ident_args(name), missing->name.text);
    return;
  }
  if (path.package) {
    jz_check_error(checker, name, "The package `%.*s` has no %s `%.*s`",
                   jz_ident_args(path.prefix), what, jz_ident_args(name));
    return;
  }

  /* The file with this name can have another package, or none */
  const jz_import* own = checker->module->imports;
  while (own && own->module->name.id != name->ident.id) {
    own = own->next;
  }
  if (own && own->module->package->name.id != name->ident.id
      && own->name.id == own->module->package->name.id) {
    jz_check_error(checker, name,
                   "Unknown %s `%.*s`, %s doesn't have `package %.*s;`", what,
                   jz_ident_args(name), own->module->file, jz_ident_args(name));
    return;
  }

  /* Its names are only known when some file imports it */
  jz_name package = {0};
  if (jz_module_is_library(name->ident.id)) {
    package = (jz_name){
      jz_module_library_name(name->ident.id),
      name->ident.id,
    };
  }
  const jz_symbol* symbol = checker->symbols;
  for (; symbol && !package.id; symbol = symbol->next) {
    if (symbol->is_exported && name->ident.id == symbol->name) {
      package = symbol->module->package->name;
    }
  }

  const jz_import* import = checker->module->imports;
  while (package.id && import
         && import->module->package->name.id != package.id) {
    import = import->next;
  }
  if (!package.id || import
      || checker->module->package->name.id == package.id) {
    jz_check_error(checker, name, "Unknown %s `%.*s`", what,
                   jz_ident_args(name));
  } else if (jz_module_is_library(package.id)) {
    jz_check_error(checker, name, "Unknown %s `%.*s`, it needs `import %s;`",
                   what, jz_ident_args(name), package.text);
  } else {
    jz_check_error(checker, name,
                   "Unknown %s `%.*s`, this file doesn't import its package "
                   "`%s`",
                   what, jz_ident_args(name), package.text);
  }
}

/* Returns false after an error */
static bool
jz_check_path(jz_checker* checker, const jz_ast_node* node, jz_path* out)
{
  const jz_token* first = jz_node_ident(node);
  *out = (jz_path){.name = first};
  size_t count = jz_node_count(node, JZ_RULE_PATH_TAIL);
  if (count == 0) {
    return true;
  }

  const jz_ast_node* tail = jz_node_child(node, JZ_RULE_PATH_TAIL);
  out->name = jz_node_ident(tail);
  out->prefix = first;
  out->package = jz_find_package(checker, first);
  if (!out->package) {
    jz_check_unknown(checker, "package", (jz_path){.name = first});
    return false;
  }
  if (count > 1) {
    jz_check_error(checker, out->name, "`%.*s.%.*s` is not a package",
                   jz_ident_args(first), jz_ident_args(out->name));
    return false;
  }

  return true;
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

static jz_variable*
jz_find_local_in(const jz_scope* scope, const jz_token* name)
{
  jz_binding* binding = scope->bindings;
  while (binding && binding->local->name.id != name->ident.id) {
    binding = binding->next;
  }

  return binding ? binding->local : NULL;
}

static void
jz_check_bind(jz_checker* checker, jz_scope* scope, jz_variable* local)
{
  jz_binding* binding = jz_check_new(checker, jz_binding, 1);
  *binding = (jz_binding){.local = local, .next = scope->bindings};
  scope->bindings = binding;
}

/* The variable of a place like `a.b.c`, or NULL for other expressions */
static const jz_variable*
jz_place_variable(const jz_expr* expr)
{
  while (expr->kind == JZ_EXPR_FIELD) {
    expr = expr->field.object;
  }

  return expr->kind == JZ_EXPR_LOCAL || expr->kind == JZ_EXPR_GLOBAL
         ? expr->variable
         : NULL;
}

/* Only compares the fields, the variables can be different */
static bool
jz_has_same_fields(const jz_expr* a, const jz_expr* b)
{
  while (a->kind == JZ_EXPR_FIELD && b->kind == JZ_EXPR_FIELD
         && a->field.field == b->field.field) {
    a = a->field.object;
    b = b->field.object;
  }

  return a->kind != JZ_EXPR_FIELD && b->kind != JZ_EXPR_FIELD;
}

static bool
jz_has_fact(const jz_fact* fact,
            const jz_variable* variable,
            const jz_expr* place)
{
  while (fact
         && (jz_place_variable(fact->place) != variable
             || !jz_has_same_fields(fact->place, place))) {
    fact = fact->next;
  }

  return fact != NULL;
}

/* What is known about a variable is also known about its copy in a closure */
static bool
jz_is_never_null(const jz_checker* checker, const jz_expr* place)
{
  const jz_variable* variable = jz_place_variable(place);
  const jz_fact* facts = checker->state.facts;
  const jz_closure* closure = checker->closure;
  while (variable && !jz_has_fact(facts, variable, place)) {
    const jz_capture* capture = closure ? closure->captures : NULL;
    while (capture && capture->local != variable) {
      capture = capture->next;
    }
    if (!capture) {
      return false;
    }
    variable = capture->source;
    facts = closure->facts;
    closure = closure->parent;
  }

  return variable != NULL;
}

/* Each variable has only one copy in a closure */
static jz_variable*
jz_check_capture(jz_checker* checker, jz_closure* closure, jz_variable* source)
{
  jz_capture* capture = closure->captures;
  for (; capture; capture = capture->next) {
    if (capture->source == source) {
      return capture->local;
    }
  }

  jz_variable* local = jz_check_new(checker, jz_variable, 1);
  *local = (jz_variable){
    .name = source->name,
    .type = source->type,
    .flags = JZ_VARIABLE_CAPTURED,
  };

  capture = jz_check_new(checker, jz_capture, 1);
  *capture = (jz_capture){.source = source, .local = local};
  *closure->last_capture = capture;
  closure->last_capture = &capture->next;
  ++closure->capture_count;
  return local;
}

static jz_variable*
jz_find_local_from(jz_checker* checker, jz_scope* scope, const jz_token* name)
{
  for (; scope; scope = scope->parent) {
    jz_variable* local = jz_find_local_in(scope, name);
    if (local) {
      return local;
    }

    if (scope->closure) {
      local = jz_find_local_from(checker, scope->parent, name);
      return local ? jz_check_capture(checker, scope->closure, local) : NULL;
    }
  }

  return NULL;
}

/* A closure captures the locals from outside of it that this finds */
static jz_variable*
jz_find_local(jz_checker* checker, const jz_token* name)
{
  return jz_find_local_from(checker, checker->scope, name);
}

/* In expressions, variables and types of the own package hide packages */
static const jz_package*
jz_find_visible_package(jz_checker* checker, const jz_token* name)
{
  const jz_package* package = jz_find_package(checker, name);
  if (!package || jz_find_local(checker, name)
      || jz_find_own_symbol(checker, JZ_SPACE_VALUES, name)
      || jz_find_own_symbol(checker, JZ_SPACE_TYPES, name)) {
    return NULL;
  }

  return package;
}

static bool
jz_find_path(jz_checker* checker, const jz_ast_node* node, jz_path* out)
{
  if (jz_node_is(node, JZ_RULE_NAME)) {
    *out = (jz_path){.name = jz_node_ident(node)};
    return true;
  }

  if (node->kind != JZ_AST_NODE_MEMBER
      || !jz_node_is(node->member.object, JZ_RULE_NAME)) {
    return false;
  }

  *out = (jz_path){
    .package =
      jz_find_visible_package(checker, jz_node_ident(node->member.object)),
    .prefix = jz_node_ident(node->member.object),
    .name = node->member.name,
  };
  return out->package != NULL;
}

static jz_variable*
jz_find_path_local(jz_checker* checker, jz_path path)
{
  return path.package ? NULL : jz_find_local(checker, path.name);
}

/* Also true for the defaults of fields, which are functions of their own */
static bool
jz_is_in_function(const jz_checker* checker)
{
  return checker->result != NULL;
}

/* Every closure around the current code gets a copy */
static jz_variable*
jz_check_capture_global(jz_checker* checker,
                        const jz_scope* scope,
                        jz_variable* global)
{
  while (scope && !scope->closure) {
    scope = scope->parent;
  }
  if (!scope) {
    return global;
  }

  jz_variable* source =
    jz_check_capture_global(checker, scope->parent, global);
  return jz_check_capture(checker, scope->closure, source);
}

/* Functions find the globals too, but only to report that they can't use them */
static jz_variable*
jz_find_variable(jz_checker* checker, jz_path path)
{
  jz_variable* local = jz_find_path_local(checker, path);
  if (local) {
    return local;
  }

  jz_variable* global = jz_find_global(checker, path);
  return global && !jz_is_in_function(checker)
         ? jz_check_capture_global(checker, checker->scope, global)
         : global;
}

static jz_method*
jz_find_method(const jz_struct_decl* decl, const jz_token* name)
{
  jz_method* method = decl->methods;
  while (method && method->name.id != name->ident.id) {
    method = method->next;
  }

  return method;
}

static bool
jz_find_field(const jz_struct_info* info, const jz_token* name, size_t* out)
{
  for (size_t i = 0; i < info->fields.count; ++i) {
    if (info->fields.items[i].name.id == name->ident.id) {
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
      || jz_ident_is(name, "Self");
}

static const jz_type*
jz_find_simple_type(const jz_checker* checker, const jz_token* name)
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
  const jz_generic* generic = checker->generic;
  for (size_t i = 0; generic && i < generic->params.count; ++i) {
    if (generic->params.items[i]->param.id == name->ident.id) {
      return checker->types.items[i];
    }
  }

  return NULL;
}

static bool
jz_check_type_args(jz_checker* checker,
                   const jz_ast_node* node,
                   const jz_token* token,
                   const jz_generic* generic,
                   jz_type_list types);

/* The list is NULL without `<...>` */
static const jz_type*
jz_check_enum_type(jz_checker* checker,
                   const jz_token* name,
                   const jz_enum_decl* decl,
                   const jz_ast_node* list)
{
  if (!decl->generic) {
    return decl->type;
  }

  if (!list) {
    jz_check_error(checker, name, "`%.*s` needs a type, like in `%.*s<%s>`",
                   jz_ident_args(name), jz_ident_args(name),
                   decl->info->params.count > 1 ? "int, string" : "int");
    return &jz_type_error;
  }

  jz_type_list types = jz_check_new_types(checker, decl->info->params.count);
  if (!jz_check_type_args(checker, list, name, decl->generic, types)) {
    return &jz_type_error;
  }

  return jz_check_require(
    checker, jz_type_enum(checker->types_table, decl->info, types));
}

static const jz_type*
jz_check_named_type(jz_checker* checker,
                    const jz_ast_node* node,
                    const jz_ast_node* list)
{
  jz_path path;
  if (!jz_check_path(checker, node, &path)) {
    return &jz_type_error;
  }

  const jz_token* name = path.name;
  const jz_type* type =
    path.package ? NULL : jz_find_simple_type(checker, name);
  const jz_symbol* symbol =
    type ? NULL : jz_find_symbol(checker, JZ_SPACE_TYPES, path);
  if (!type && !symbol) {
    jz_check_unknown(checker, "type", path);
    return &jz_type_error;
  }

  bool is_generic = symbol && symbol->kind == JZ_SYMBOL_ENUM
                 && symbol->enumeration->generic;
  if (list && !is_generic) {
    jz_check_error(checker, name, "`%.*s` is not generic",
                   jz_ident_args(name));
    return &jz_type_error;
  }
  if (type) {
    return type;
  }

  switch (symbol->kind) {
    case JZ_SYMBOL_STRUCT:
      return symbol->structure->type;
    case JZ_SYMBOL_ENUM:
      return jz_check_enum_type(checker, name, symbol->enumeration, list);
    default:
      jz_check_error(checker, name,
                     "The trait `%.*s` can't be used as a type yet",
                     jz_ident_args(name));
      return &jz_type_error;
  }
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
      return true;
    case JZ_TYPE_ENUM:
      if (!type->enum_info->has_values) {
        return true;
      }
      jz_check_error(checker, token,
                     "Dictionary keys can't be %s, because its members have "
                     "values",
                     type->enum_info->name.text);
      return false;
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
  jz_type_list params = jz_check_new_types(checker, count);

  size_t i = 0;
  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (jz_node_is(child, JZ_RULE_TYPE)) {
      params.items[i++] = jz_check_type(checker, child);
    }
  }

  const jz_type* result = jz_check_return_type(checker, node);
  return jz_check_require(
    checker, jz_type_function(checker->types_table, params, result));
}

static const jz_type*
jz_check_type(jz_checker* checker, const jz_ast_node* node)
{
  node = jz_node_first(node);

  switch (node->rule) {
    case JZ_RULE_NAMED_TYPE:
      return jz_check_named_type(checker, jz_node_first(node),
                                 jz_node_child(node, JZ_RULE_TYPE_LIST));
    case JZ_RULE_OPTIONAL_TYPE: {
      const jz_type* element =
        jz_check_type(checker, jz_node_child(node, JZ_RULE_TYPE));
      bool is_copy = checker->generic && !checker->is_pattern;
      if (element->kind == JZ_TYPE_OPTIONAL && !is_copy) {
        jz_check_error(checker, jz_node_token(node),
                       "The type is already optional");
      }
      return jz_check_require(checker,
                              jz_type_optional(checker->types_table, element));
    }
    case JZ_RULE_ARRAY_TYPE: {
      const jz_type* element =
        jz_check_type(checker, jz_node_child(node, JZ_RULE_TYPE));
      return jz_check_require(checker,
                              jz_type_array(checker->types_table, element));
    }
    case JZ_RULE_DICT_TYPE: {
      const jz_ast_node* key_node = jz_node_child(node, JZ_RULE_TYPE);
      const jz_type* key = jz_check_type(checker, key_node);
      const jz_type* value = jz_check_type(checker, jz_node_expression(node));
      if (!jz_check_key_type(checker, jz_node_token(key_node), key)) {
        return &jz_type_error;
      }
      return jz_check_require(checker,
                              jz_type_dict(checker->types_table, key, value));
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

static const jz_type*
jz_check_replace(jz_checker* checker,
                 const jz_type* type,
                 jz_type_list params,
                 jz_type_list types);

/* The type of a variable or a field where it is used */
static const jz_type*
jz_check_narrow(jz_checker* checker,
                const jz_token* name,
                const jz_type* type,
                bool is_never_null)
{
  jz_generic* generic = checker->generic;
  if (generic && !checker->is_pattern) {
    const jz_narrowed* narrowed = generic->narrowed;
    while (narrowed && narrowed->token != name) {
      narrowed = narrowed->next;
    }
    return narrowed ? jz_check_replace(checker, narrowed->type,
                                       generic->params, checker->types)
                    : type;
  }

  if (!is_never_null || type->kind != JZ_TYPE_OPTIONAL) {
    return type;
  }

  if (generic) {
    jz_narrowed* narrowed = jz_check_new(checker, jz_narrowed, 1);
    *narrowed = (jz_narrowed){name, type->element, generic->narrowed};
    generic->narrowed = narrowed;
  }

  return type->element;
}

static jz_expr*
jz_expr_new_variable(jz_checker* checker,
                     const jz_token* token,
                     jz_variable* variable,
                     const jz_type* type)
{
  bool is_global = variable->flags & JZ_VARIABLE_GLOBAL;
  jz_expr_kind kind = is_global ? JZ_EXPR_GLOBAL : JZ_EXPR_LOCAL;
  jz_expr* expr = jz_expr_new(checker, kind, token, type);
  expr->variable = variable;
  if (checker->assignment && checker->assignment->global == variable) {
    jz_global_read* read = jz_check_new(checker, jz_global_read, 1);
    *read = (jz_global_read){expr, checker->assignment->reads};
    checker->assignment->reads = read;
  }

  return expr;
}

/* With `narrow`, something that can't be null here has a type without `?` */
static jz_expr*
jz_check_name_expr(jz_checker* checker, jz_path path, bool narrow)
{
  const jz_token* name = path.name;
  jz_variable* variable = jz_find_variable(checker, path);
  if (variable) {
    bool is_global = variable->flags & JZ_VARIABLE_GLOBAL;
    if (is_global && jz_is_in_function(checker)) {
      jz_check_error(checker, name,
                     "`%s` is a global variable, functions and defaults can't "
                     "use it",
                     variable->name.text);
      return jz_expr_error(checker, name);
    }

    jz_expr* expr =
      jz_expr_new_variable(checker, name, variable, variable->type);
    if (narrow) {
      expr->type = jz_check_narrow(checker, name, expr->type,
                                   jz_is_never_null(checker, expr));
    }
    return expr;
  }

  const jz_hir_function* function = jz_find_function(checker, path);
  if (function) {
    if (function->generic) {
      jz_check_error(checker, name,
                     "`%s` is generic, so it can only be called",
                     function->name);
      return jz_expr_error(checker, name);
    }

    jz_expr* expr =
      jz_expr_new(checker, JZ_EXPR_FUNCTION, name, function->type);
    expr->function = function;
    return expr;
  }

  if (jz_find_symbol(checker, JZ_SPACE_TYPES, path)) {
    jz_check_error(checker, name, "`%.*s` is a type, not a value",
                   jz_ident_args(name));
  } else if (!path.package && jz_ident_is(name, "cast")) {
    jz_check_error(checker, name, "`cast` can only be called");
  } else {
    jz_check_unknown(checker, "name", path);
  }
  return jz_expr_error(checker, name);
}

static bool
jz_is_number_type(const jz_type* type)
{
  return type->kind == JZ_TYPE_INT || type->kind == JZ_TYPE_FLOAT;
}

static jz_expr*
jz_check_unary(jz_checker* checker, const jz_token* op, jz_expr* operand)
{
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

  if (!jz_is_number_type(operand->type)) {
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
  bool ok = jz_type_join(checker->types_table, inner, rhs->type, &type);
  jz_check_require(checker, ok ? op : NULL);
  if (!type) {
    jz_check_assignable(checker, op, rhs->type, inner,
                        "The right side of `??`");
    return jz_expr_error(checker, op);
  }

  return jz_expr_new_binary(checker, JZ_EXPR_COALESCE, op, type, lhs, rhs);
}

static jz_expr*
jz_expr_new_call(jz_checker* checker,
                 const jz_token* token,
                 const jz_hir_function* function,
                 const jz_type* result);

/* `a..b` is short for `range(a, b)` */
static jz_expr*
jz_check_range(jz_checker* checker,
               const jz_token* op,
               jz_expr* lhs,
               jz_expr* rhs)
{
  const jz_symbol* symbol = checker->builtins;
  while (symbol->name != jz_id_of("range")) {
    symbol = symbol->next;
  }

  const jz_hir_function* function = symbol->function;
  jz_expr* expr = jz_expr_new_call(checker, op, function,
                                   function->type->function.result);
  expr->call.args = jz_check_new(checker, jz_call_arg, 2);
  expr->call.args[0] = (jz_call_arg){.value = lhs, .slot = 0};
  expr->call.args[1] = (jz_call_arg){.value = rhs, .slot = 1};
  expr->call.arg_count = 2;
  return expr;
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
    case JZ_TOKEN_PUNCT_DOT_DOT:
      if (lhs->type->kind != JZ_TYPE_INT || rhs->type->kind != JZ_TYPE_INT) {
        jz_check_error(checker, op, "`..` needs two ints, not %s and %s",
                       lhs_text, rhs_text);
        return jz_expr_error(checker, op);
      }
      return jz_check_range(checker, op, lhs, rhs);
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
  bool is_number = jz_is_number_type(lhs->type);
  bool has_strings = kind == JZ_BINARY_ADD || kind >= JZ_BINARY_LT;
  bool is_text = has_strings && lhs->type->kind == JZ_TYPE_STRING;
  if (kind == JZ_BINARY_EQ || kind == JZ_BINARY_NE) {
    if (lhs->type->kind == JZ_TYPE_VOID
        || (!jz_type_assignable(lhs->type, rhs->type)
            && !jz_type_assignable(rhs->type, lhs->type))) {
      jz_check_error(checker, op, "`%s` can't compare %s and %s",
                     spelling, lhs_text, rhs_text);
      return jz_expr_error(checker, op);
    }
  } else if (lhs->type != rhs->type || !(is_number || is_text)) {
    jz_check_error(checker, op, "`%s` needs two %s, not %s and %s", spelling,
                   has_strings ? "ints, two floats or two strings"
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
jz_check_bad_call(jz_checker* checker, const jz_ast_node* node);

static const jz_ast_node*
jz_node_ungroup(const jz_ast_node* node)
{
  while (jz_node_is(node, JZ_RULE_GROUP)) {
    node = jz_node_expression(node);
  }

  return node;
}

static bool
jz_node_is_null(const jz_ast_node* node)
{
  node = jz_node_ungroup(node);
  if (!jz_node_is(node, JZ_RULE_LITERAL)) {
    return false;
  }

  const jz_token* token = jz_node_token(node);
  return token->kind == JZ_TOKEN_KEYWORD
      && token->keyword == JZ_TOKEN_KEYWORD_NULL;
}

/* What is known where two paths meet. Dead ones never get there */
static jz_state
jz_check_join(jz_checker* checker, jz_state a, jz_state b)
{
  if (a.is_dead) {
    return b;
  }
  if (b.is_dead || a.facts == b.facts) {
    return a;
  }

  jz_state joined = {0};
  for (const jz_fact* fact = a.facts; fact; fact = fact->next) {
    if (jz_has_fact(b.facts, jz_place_variable(fact->place), fact->place)) {
      jz_fact* copy = jz_check_new(checker, jz_fact, 1);
      *copy = *fact;
      copy->next = joined.facts;
      joined.facts = copy;
    }
  }

  return joined;
}

/* The place can't be null anymore. Does nothing for other expressions */
static void
jz_check_remember(jz_checker* checker, jz_state* state, const jz_expr* place)
{
  const jz_variable* variable = jz_place_variable(place);
  if (!variable) {
    return;
  }

  const jz_type* type =
    place->kind == JZ_EXPR_FIELD ? jz_declared_type(place) : variable->type;
  if (type->kind == JZ_TYPE_OPTIONAL) {
    jz_fact* fact = jz_check_new(checker, jz_fact, 1);
    *fact = (jz_fact){place, state->facts};
    state->facts = fact;
  }
}

static jz_expr*
jz_check_member(jz_checker* checker, const jz_ast_node* node, bool narrow);

/* Comparing with null and `??` are fine even if the value can't be null */
static jz_expr*
jz_check_maybe_null_expr(jz_checker* checker, const jz_ast_node* node)
{
  node = jz_node_ungroup(node);
  if (jz_node_is(node, JZ_RULE_NAME)) {
    return jz_check_name_expr(
      checker, (jz_path){.name = jz_node_ident(node)}, false);
  }

  return node->kind == JZ_AST_NODE_MEMBER
         ? jz_check_member(checker, node, false)
         : jz_check_expr(checker, node);
}

static jz_expr*
jz_check_null_comparison(jz_checker* checker,
                         const jz_ast_node* node,
                         jz_outcome* out)
{
  const jz_token* op = node->binary.op;
  jz_expr* lhs = jz_check_maybe_null_expr(checker, node->binary.lhs);
  jz_expr* rhs = jz_check_maybe_null_expr(checker, node->binary.rhs);
  jz_expr* expr = jz_check_operator(checker, op, lhs, rhs);
  if (!jz_expr_failed(expr)) {
    bool is_equal = op->punct == JZ_TOKEN_PUNCT_EQUAL_EQUAL;
    const jz_expr* value = jz_node_is_null(node->binary.lhs) ? rhs : lhs;
    jz_check_remember(checker, is_equal ? &out->no : &out->yes, value);
  }

  return expr;
}

/* Whether `<` follows something that can only be called */
static bool
jz_is_generic_name(jz_checker* checker, const jz_ast_node* node)
{
  jz_path path;
  if (!jz_find_path(checker, node, &path)
      || jz_find_path_local(checker, path)) {
    return false;
  }

  const jz_hir_function* function = jz_find_function(checker, path);
  return function ? function->generic != NULL
                  : !path.package && jz_ident_is(path.name, "cast");
}

/* Checks an expression, and finds what is known if it is true or false */
static jz_expr*
jz_check_outcome(jz_checker* checker, const jz_ast_node* node, jz_outcome* out)
{
  const jz_state state = checker->state;
  *out = (jz_outcome){state, state};
  node = jz_node_ungroup(node);

  if (node->kind == JZ_AST_NODE_UNARY) {
    const jz_token* op = node->unary.op;
    jz_outcome inner;
    jz_expr* operand = jz_check_outcome(checker, node->unary.operand, &inner);
    if (op->punct == JZ_TOKEN_PUNCT_BANG) {
      *out = (jz_outcome){.yes = inner.no, .no = inner.yes};
    }
    return jz_check_unary(checker, op, operand);
  }

  if (node->kind != JZ_AST_NODE_BINARY) {
    jz_expr* expr = jz_check_expr(checker, node);
    if (expr->kind == JZ_EXPR_BOOL) {
      out->yes.is_dead |= !expr->boolean;
      out->no.is_dead |= expr->boolean;
    }
    return expr;
  }

  const jz_token* op = node->binary.op;
  switch (op->punct) {
    case JZ_TOKEN_PUNCT_AMP_AMP:
    case JZ_TOKEN_PUNCT_PIPE_PIPE: {
      bool is_and = op->punct == JZ_TOKEN_PUNCT_AMP_AMP;
      jz_outcome left;
      jz_outcome right;
      jz_expr* lhs = jz_check_outcome(checker, node->binary.lhs, &left);
      checker->state = is_and ? left.yes : left.no;
      jz_expr* rhs = jz_check_outcome(checker, node->binary.rhs, &right);
      checker->state = state;
      if (is_and) {
        out->yes = right.yes;
        out->no = jz_check_join(checker, left.no, right.no);
      } else {
        out->yes = jz_check_join(checker, left.yes, right.yes);
        out->no = right.no;
      }
      return jz_check_operator(checker, op, lhs, rhs);
    }
    case JZ_TOKEN_PUNCT_EQUAL_EQUAL:
    case JZ_TOKEN_PUNCT_BANG_EQUAL:
      if (jz_node_is_null(node->binary.lhs)
          || jz_node_is_null(node->binary.rhs)) {
        return jz_check_null_comparison(checker, node, out);
      }
      break;
    case JZ_TOKEN_PUNCT_LESS:
      if (jz_is_generic_name(checker, node->binary.lhs)) {
        const jz_token* name = jz_node_token(node->binary.lhs);
        jz_check_error(checker, op,
                       "Types need `::` before them, like in "
                       "`%.*s::<int>(...)`",
                       jz_ident_args(name));
        return jz_expr_error(checker, op);
      }
      break;
    default:
      break;
  }

  jz_expr* lhs = op->punct == JZ_TOKEN_PUNCT_QUESTION_QUESTION
                 ? jz_check_maybe_null_expr(checker, node->binary.lhs)
                 : jz_check_expr(checker, node->binary.lhs);
  jz_expr* rhs = jz_check_expr(checker, node->binary.rhs);
  return jz_check_operator(checker, op, lhs, rhs);
}

/* `cast::<float>(x)` */
static jz_expr*
jz_check_cast(jz_checker* checker, const jz_ast_node* node)
{
  const jz_ast_node* type_args = node->call.type_args;
  const jz_ast_node* arg = node->call.args.first;
  if (!type_args || jz_node_count(type_args, JZ_RULE_TYPE) != 1
      || !arg || arg->next || jz_node_is(arg, JZ_RULE_NAMED_ARG)) {
    jz_check_error(checker, jz_node_token(node),
                   "`cast` needs a type and a value, like in `cast::<int>(x)`");
    return jz_check_bad_call(checker, node);
  }

  const jz_ast_node* type_node = jz_node_child(type_args, JZ_RULE_TYPE);
  const jz_token* token = jz_node_token(type_node);
  jz_expr* operand = jz_check_expr(checker, arg);
  const jz_type* to = jz_check_type(checker, type_node);
  if (jz_expr_failed(operand) || to->kind == JZ_TYPE_ERROR) {
    return jz_expr_error(checker, token);
  }

  const jz_type* from = operand->type;
  if (from->kind == JZ_TYPE_STRUCT && from != to
      && jz_type_assignable(from, to)) {
    jz_expr* expr = jz_expr_new(checker, JZ_EXPR_WIDEN, token, to);
    expr->operand = operand;
    return expr;
  }

  /* Other values look the same either way, only the static type changes */
  if (jz_type_assignable(from, to)) {
    operand->type = to;
    return operand;
  }

  if (jz_is_number_type(from) && jz_is_number_type(to)) {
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
  jz_path path;
  if (!jz_find_path(checker, node, &path)
      || jz_find_path_local(checker, path)) {
    return NULL;
  }

  /* The variables and functions of the own package hide an enum */
  const jz_symbol* symbol = jz_find_symbol(checker, JZ_SPACE_TYPES, path);
  if (!symbol || symbol->kind != JZ_SYMBOL_ENUM
      || jz_find_own_symbol(checker, JZ_SPACE_VALUES, path.name)) {
    return NULL;
  }

  return symbol->enumeration;
}

/* Reports members that don't exist */
static bool
jz_check_find_member(jz_checker* checker,
                     const jz_enum_info* info,
                     const jz_token* name,
                     size_t* out)
{
  for (size_t i = 0; i < info->member_count; ++i) {
    if (info->members[i].name.id == name->ident.id) {
      *out = i;
      return true;
    }
  }

  jz_check_error(checker, name, "The enum `%s` has no member `%.*s`",
                 info->name.text, jz_ident_args(name));
  return false;
}

static jz_expr*
jz_check_enum_member(jz_checker* checker,
                     const jz_enum_decl* decl,
                     const jz_token* name)
{
  size_t member;
  if (!jz_check_find_member(checker, decl->info, name, &member)) {
    return jz_expr_error(checker, name);
  }

  if (decl->constructors[member]) {
    jz_check_error(checker, name, "`%s` needs its values in parentheses",
                   decl->constructors[member]->name);
    return jz_expr_error(checker, name);
  }

  const jz_type* type = decl->type;
  if (decl->generic) {
    jz_type_list types = jz_check_new_types(checker, decl->info->params.count);
    for (size_t i = 0; i < types.count; ++i) {
      types.items[i] = &jz_type_unknown;
    }
    type = jz_check_require(
      checker, jz_type_enum(checker->types_table, decl->info, types));
  }

  jz_expr* expr = jz_expr_new(checker, JZ_EXPR_ENUM, name, type);
  expr->member = member;
  return expr;
}

static void
jz_check_maybe_null(jz_checker* checker,
                    const jz_expr* expr,
                    const jz_token* token)
{
  char text[JZ_TYPE_TEXT_MAX];
  jz_type_format(expr->type, text, sizeof(text));
  const jz_variable* variable = jz_place_variable(expr);
  if (!variable) {
    jz_check_error(checker, token,
                   "The value is %s and may be null, use `??` first", text);
    return;
  }

  const char* name = variable->name.text;
  if (expr->kind == JZ_EXPR_FIELD) {
    const jz_struct_info* info = expr->field.object->type->struct_info;
    name = info->fields.items[expr->field.field].name.text;
  }
  jz_check_error(checker, token,
                 "`%s` is %s and may be null, compare it with null or use "
                 "`??` first",
                 name, text);
}

/* The methods that Jazz itself has. The fields of a struct come first */
static const jz_hir_function*
jz_find_builtin_method(const jz_checker* checker,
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

  const jz_symbol* found = NULL;
  if (type->kind == JZ_TYPE_ARRAY || type->kind == JZ_TYPE_EMPTY_ARRAY) {
    found = jz_find_builtin(checker->array_methods, name);
  } else if (type->kind == JZ_TYPE_STRING) {
    found = jz_find_builtin(checker->string_methods, name);
  } else if (type->kind == JZ_TYPE_DICT || type->kind == JZ_TYPE_EMPTY_DICT) {
    found = jz_find_builtin(checker->dict_methods, name);
  }

  found = found ? found : jz_find_builtin(checker->any_methods, name);
  return found ? found->function : NULL;
}

static jz_expr*
jz_check_field_of(jz_checker* checker,
                  jz_expr* object,
                  const jz_token* name,
                  bool narrow)
{
  if (jz_expr_failed(object)) {
    return object;
  }

  char text[JZ_TYPE_TEXT_MAX];
  jz_type_format(object->type, text, sizeof(text));

  const jz_type* type = object->type;
  bool is_struct = type->kind == JZ_TYPE_STRUCT;
  size_t field;
  if (is_struct && jz_find_field(type->struct_info, name, &field)) {
    const jz_type* field_type = type->struct_info->fields.items[field].type;
    jz_expr* expr = jz_expr_new(checker, JZ_EXPR_FIELD, name, field_type);
    expr->field.object = object;
    expr->field.field = field;
    if (narrow) {
      expr->type = jz_check_narrow(checker, name, field_type,
                                   jz_is_never_null(checker, expr));
    }
    return expr;
  }

  if (type->kind == JZ_TYPE_OPTIONAL) {
    jz_check_maybe_null(checker, object, name);
  } else if ((is_struct && jz_find_method(jz_struct_of(checker, type), name))
             || jz_find_builtin_method(checker, type, name)) {
    jz_check_error(checker, name, "The method `%.*s` can only be called",
                   jz_ident_args(name));
  } else {
    jz_check_error(checker, name, "%s has no field `%.*s`",
                   text, jz_ident_args(name));
  }
  return jz_expr_error(checker, name);
}

static jz_expr*
jz_check_member(jz_checker* checker, const jz_ast_node* node, bool narrow)
{
  const jz_enum_decl* decl = jz_check_enum_name(checker, node->member.object);
  if (decl) {
    return jz_check_enum_member(checker, decl, node->member.name);
  }

  jz_path path;
  if (jz_find_path(checker, node, &path)) {
    return jz_check_name_expr(checker, path, narrow);
  }

  jz_expr* object = jz_check_expr(checker, node->member.object);
  return jz_check_field_of(checker, object, node->member.name, narrow);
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
  } else if (object->type->kind == JZ_TYPE_STRING) {
    if (!jz_check_assignable(checker, token, index->type, &jz_type_int,
                             "A string index")) {
      return jz_expr_error(checker, token);
    }
    type = &jz_type_string;
  } else if (object->type->kind == JZ_TYPE_DICT) {
    if (!jz_check_assignable(checker, token, index->type,
                             object->type->dict.key, "The key")) {
      return jz_expr_error(checker, token);
    }
    type = jz_type_optional(checker->types_table, object->type->dict.value);
    jz_check_require(checker, type);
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

/* Checks the arguments and finds their parameters, but ignores the types */
static bool
jz_check_args(jz_checker* checker,
              const jz_ast_node* node,
              const jz_token* token,
              const jz_hir_function* function,
              size_t param_count,
              jz_call_arg* args,
              size_t first_slot)
{
  size_t arg_count = first_slot;

  const jz_ast_node* item = node->call.args.first;
  for (; item; item = item->next) {
    const jz_ast_node* arg = item;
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
             && function->params[slot].name.id != name->ident.id) {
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

  return true;
}

/* Skips the arguments that jz_check_args didn't get to */
static void
jz_check_arg_types(jz_checker* checker,
                   const jz_ast_node* node,
                   const jz_hir_function* function,
                   const jz_type* type,
                   const jz_call_arg* args,
                   size_t first_slot)
{
  size_t i = first_slot;
  const jz_ast_node* item = node->call.args.first;
  for (; item; item = item->next) {
    if (i == type->function.params.count || !args[i].value) {
      return;
    }

    const jz_ast_node* arg = item;
    if (jz_node_is(arg, JZ_RULE_NAMED_ARG)) {
      arg = jz_node_expression(arg);
    }

    size_t slot = args[i].slot;
    char what[128];
    if (function) {
      jz_utf8_format(what, sizeof(what), "The argument `%s`",
                     function->params[slot].name.text);
    } else {
      snprintf(what, sizeof(what), "Argument %zu", slot + 1);
    }

    jz_check_assignable(checker, jz_node_token(arg), args[i].value->type,
                        type->function.params.items[slot], what);
    ++i;
  }
}

/* Puts types in the place of the parameters */
static jz_type_list
jz_check_replace_all(jz_checker* checker,
                     jz_type_list from,
                     jz_type_list params,
                     jz_type_list types)
{
  jz_type_list replaced = jz_check_new_types(checker, from.count);
  for (size_t i = 0; i < from.count; ++i) {
    replaced.items[i] =
      jz_check_replace(checker, from.items[i], params, types);
  }

  return replaced;
}

static const jz_type*
jz_check_replace(jz_checker* checker,
                 const jz_type* type,
                 jz_type_list params,
                 jz_type_list types)
{
  jz_type_table* table = checker->types_table;
  switch (type->kind) {
    case JZ_TYPE_PARAM:
      for (size_t i = 0; i < params.count; ++i) {
        if (params.items[i] == type) {
          return types.items[i];
        }
      }
      return type;
    case JZ_TYPE_ARRAY:
      type = jz_check_replace(checker, type->element, params, types);
      return jz_check_require(checker, jz_type_array(table, type));
    case JZ_TYPE_OPTIONAL:
      type = jz_check_replace(checker, type->element, params, types);
      return jz_check_require(checker, jz_type_optional(table, type));
    case JZ_TYPE_DICT: {
      const jz_type* key =
        jz_check_replace(checker, type->dict.key, params, types);
      const jz_type* value =
        jz_check_replace(checker, type->dict.value, params, types);
      return jz_check_require(checker, jz_type_dict(table, key, value));
    }
    case JZ_TYPE_ENUM: {
      if (type->enum_args.count == 0) {
        return type;
      }
      jz_type_list args =
        jz_check_replace_all(checker, type->enum_args, params, types);
      return jz_check_require(checker,
                              jz_type_enum(table, type->enum_info, args));
    }
    case JZ_TYPE_FUNCTION: {
      jz_type_list from = jz_check_replace_all(
        checker, type->function.params, params, types);
      const jz_type* result =
        jz_check_replace(checker, type->function.result, params, types);
      return jz_check_require(checker, jz_type_function(table, from, result));
    }
    default:
      return type;
  }
}

/*
 * Finds what the parameters in a pattern stand for when it has to accept the
 * type. The types of null, [] and [:] only count when nothing else is known.
 */
static void
jz_check_infer(jz_checker* checker,
               const jz_generic* generic,
               const jz_type* pattern,
               const jz_type* type,
               bool allow_unknown,
               jz_type_list types)
{
  switch (pattern->kind) {
    case JZ_TYPE_PARAM: {
      size_t i = 0;
      while (i < generic->params.count && generic->params.items[i] != pattern) {
        ++i;
      }
      if (i == generic->params.count
          || (!allow_unknown && !jz_type_is_known(type))) {
        return;
      }

      const jz_type* known = types.items[i];
      const jz_type* joined = type;
      if (known && pattern->param_use == JZ_PARAM_KEY) {
        return;
      }
      if (known) {
        bool ok = jz_type_join(checker->types_table, known, type, &joined);
        jz_check_require(checker, ok ? type : NULL);
      }
      types.items[i] = joined ? joined : known;
      return;
    }
    case JZ_TYPE_OPTIONAL:
      jz_check_infer(checker, generic, pattern->element,
                     type->kind == JZ_TYPE_OPTIONAL ? type->element : type,
                     allow_unknown, types);
      return;
    case JZ_TYPE_ARRAY:
      if (type->kind == JZ_TYPE_ARRAY || type->kind == JZ_TYPE_EMPTY_ARRAY) {
        const jz_type* element =
          type->kind == JZ_TYPE_ARRAY ? type->element : &jz_type_null;
        jz_check_infer(checker, generic, pattern->element, element,
                       allow_unknown, types);
      }
      return;
    case JZ_TYPE_DICT:
      if (type->kind == JZ_TYPE_DICT || type->kind == JZ_TYPE_EMPTY_DICT) {
        const jz_type* key =
          type->kind == JZ_TYPE_DICT ? type->dict.key : &jz_type_null;
        const jz_type* value =
          type->kind == JZ_TYPE_DICT ? type->dict.value : &jz_type_null;
        jz_check_infer(checker, generic, pattern->dict.key, key,
                       allow_unknown, types);
        jz_check_infer(checker, generic, pattern->dict.value, value,
                       allow_unknown, types);
      }
      return;
    case JZ_TYPE_ENUM:
      if (type->kind == JZ_TYPE_ENUM
          && type->enum_info == pattern->enum_info) {
        for (size_t i = 0; i < pattern->enum_args.count; ++i) {
          jz_check_infer(checker, generic, pattern->enum_args.items[i],
                         type->enum_args.items[i], allow_unknown, types);
        }
      }
      return;
    case JZ_TYPE_FUNCTION: {
      size_t count = pattern->function.params.count;
      if (type->kind != JZ_TYPE_FUNCTION
          || type->function.params.count != count) {
        return;
      }
      for (size_t i = 0; i < count; ++i) {
        jz_check_infer(checker, generic, pattern->function.params.items[i],
                       type->function.params.items[i], allow_unknown, types);
      }
      jz_check_infer(checker, generic, pattern->function.result,
                     type->function.result, allow_unknown, types);
      return;
    }
    default:
      return;
  }
}

/* Fills in the types. Returns false when they can't be known */
static bool
jz_check_infer_types(jz_checker* checker,
                     const jz_token* token,
                     const jz_generic* generic,
                     const jz_call_arg* args,
                     jz_type_list types)
{
  const jz_hir_function* pattern = generic->pattern;
  jz_type_list params = pattern->type->function.params;

  /* The host gets the value itself, so it doesn't matter what null could be */
  for (int pass = 0; pass < (pattern->external ? 2 : 1); ++pass) {
    jz_type_list found = jz_check_new_types(checker, types.count);
    for (size_t i = 0; i < params.count; ++i) {
      if (jz_expr_failed(args[i].value)) {
        return false;
      }
      jz_check_infer(checker, generic, params.items[args[i].slot],
                     args[i].value->type, pass > 0, found);
    }
    for (size_t i = 0; i < types.count; ++i) {
      types.items[i] = types.items[i] ? types.items[i] : found.items[i];
    }
  }

  for (size_t i = 0; i < types.count; ++i) {
    const char* name = generic->params.items[i]->param.text;
    if (!types.items[i]) {
      jz_check_error(checker, token,
                     "The type `%s` of `%s` is not known here, add it like in "
                     "`%s::<...>(...)`",
                     name, pattern->name, pattern->name);
      return false;
    }
    if (types.items[i]->kind == JZ_TYPE_VOID) {
      jz_check_error(checker, token, "The type `%s` of `%s` can't be nothing",
                     name, pattern->name);
      return false;
    }
  }

  const jz_type* result = jz_check_replace(
    checker, pattern->type->function.result, generic->params, types);
  if (!jz_type_is_known(result)) {
    char text[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, token,
                   "`%s` would return %s, add a type like in `%s::<...>(...)`",
                   pattern->name, jz_type_format(result, text, sizeof(text)),
                   pattern->name);
    return false;
  }

  return true;
}

/* Fills in the types between `<` and `>`. Returns false after an error */
static bool
jz_check_type_args(jz_checker* checker,
                   const jz_ast_node* node,
                   const jz_token* token,
                   const jz_generic* generic,
                   jz_type_list types)
{
  size_t count = jz_node_count(node, JZ_RULE_TYPE);
  if (count != types.count) {
    jz_check_error(checker, token, "`%s` has %zu type parameter%s, not %zu",
                   generic->pattern->name, types.count,
                   types.count == 1 ? "" : "s", count);
    return false;
  }

  size_t i = 0;
  bool ok = true;
  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (jz_node_is(child, JZ_RULE_TYPE)) {
      types.items[i] = jz_check_type(checker, child);
      ok &= types.items[i++]->kind != JZ_TYPE_ERROR;
    }
  }

  return ok;
}

/* Returns NULL when the text is too long */
static const char*
jz_check_type_text(jz_checker* checker, const jz_type* type)
{
  size_t size = JZ_TYPE_TEXT_MAX;
  for (; size <= JZ_MAX_TYPE_TEXT; size *= 2) {
    char* text = jz_check_new_static(checker, char, size);
    /* Text that doesn't fit is cut before a character, which has 4 bytes */
    if (strlen(jz_type_format(type, text, size)) + 4 < size) {
      return text;
    }
  }

  return NULL;
}

static const char*
jz_check_copy_name(jz_checker* checker,
                   const char* name,
                   const jz_name* types,
                   size_t count)
{
  size_t size = strlen(name) + 3;
  for (size_t i = 0; i < count; ++i) {
    size += strlen(types[i].text) + 2;
  }

  char* text = jz_check_new_static(checker, char, size);
  size_t used = (size_t)snprintf(text, size, "%s<", name);
  for (size_t i = 0; i < count; ++i) {
    used += (size_t)snprintf(text + used, size - used, "%s%s",
                             i > 0 ? ", " : "", types[i].text);
  }
  snprintf(text + used, size - used, ">");
  return text;
}

static jz_hir_function*
jz_check_add_function(jz_checker* checker,
                      const char* name,
                      const jz_token* token);

static jz_pending_body*
jz_check_add_body(jz_checker* checker,
                  jz_hir_function* function,
                  const jz_ast_node* body,
                  const jz_type* self,
                  bool is_default);

static void
jz_check_list_function(jz_checker* checker,
                       jz_hir_function* function,
                       const char* name,
                       const jz_token* token);

/* A type with fields that `json.decode` makes */
typedef struct jz_decoded
{
  const jz_type* type;
  struct jz_decoded* next;
} jz_decoded;

/* Returns false if JSON has nothing like this type */
static bool
jz_check_decoded_type(jz_checker* checker,
                      const jz_type* type,
                      jz_decoded** decoded)
{
  while (type->kind == JZ_TYPE_ARRAY || type->kind == JZ_TYPE_OPTIONAL
         || type->kind == JZ_TYPE_DICT) {
    type = type->kind == JZ_TYPE_DICT ? type->dict.value : type->element;
  }

  bool ok = true;
  for (size_t i = 0; type->kind == JZ_TYPE_ENUM && i < type->enum_args.count;
       ++i) {
    ok &= jz_check_decoded_type(checker, type->enum_args.items[i], decoded);
  }
  bool is_struct = type->kind == JZ_TYPE_STRUCT;
  if (is_struct || type->kind == JZ_TYPE_ENUM) {
    jz_decoded* item = jz_check_new(checker, jz_decoded, 1);
    *item = (jz_decoded){type, *decoded};
    *decoded = item;
  }

  return ok && type->kind != JZ_TYPE_FUNCTION
      && !(is_struct && type->struct_info->kind == JZ_STRUCT_EXTERNAL);
}

static bool
jz_check_decoded_fields(jz_checker* checker,
                        jz_field_list fields,
                        jz_decoded** decoded)
{
  bool ok = true;
  for (size_t i = 0; i < fields.count; ++i) {
    ok &= jz_check_decoded_type(checker, fields.items[i].type, decoded);
  }

  return ok;
}

/* Fields that the JSON leaves out get their default, so that has to exist */
static bool
jz_check_decoded_struct(jz_checker* checker,
                        const jz_type* type,
                        jz_decoded** decoded)
{
  jz_struct_decl* decl = jz_struct_of(checker, type);
  if (decl->is_decoded || type->struct_info->kind == JZ_STRUCT_EXTERNAL) {
    return true;
  }

  decl->is_decoded = true;
  for (size_t i = 0; i < decl->info->fields.count; ++i) {
    jz_field* field = &decl->info->fields.items[i];
    const jz_field_default* source = &decl->defaults[i];
    if (!source->value) {
      continue;
    }
    if (!source->is_listed) {
      const char* name = jz_check_join_name(checker, decl->info->name.text,
                                            field->name.text);
      jz_check_list_function(checker, source->body, name,
                             jz_node_token(source->value));
      decl->defaults[i].is_listed = true;
    }
    field->default_function = source->body->index + 1;
  }

  return jz_check_decoded_fields(checker, decl->info->fields, decoded);
}

static void
jz_check_decoded(jz_checker* checker,
                 const jz_token* token,
                 const jz_type* type)
{
  jz_decoded* decoded = NULL;
  bool ok = jz_check_decoded_type(checker, type, &decoded);
  while (decoded) {
    const jz_type* next = decoded->type;
    decoded = decoded->next;
    if (next->kind == JZ_TYPE_STRUCT) {
      ok &= jz_check_decoded_struct(checker, next, &decoded);
      continue;
    }

    jz_enum_decl* decl = checker->enums;
    while (decl->info != next->enum_info) {
      decl = decl->next;
    }
    if (!decl->is_decoded) {
      decl->is_decoded = true;
      for (size_t i = 0; i < decl->info->member_count; ++i) {
        ok &= jz_check_decoded_fields(
          checker, decl->info->members[i].values, &decoded);
      }
    }
  }

  if (!ok) {
    char text[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, token,
                   "`json.decode` can't make %s, JSON has no functions or "
                   "handles",
                   jz_type_format(type, text, sizeof(text)));
  }
}

/* Returns the function for the types, or NULL when there are too many */
static const jz_hir_function*
jz_check_copy(jz_checker* checker,
              const jz_token* token,
              jz_generic* generic,
              jz_type_list types)
{
  for (const jz_copy* copy = generic->copies; copy; copy = copy->next) {
    if (jz_type_list_same(copy->types, types)) {
      return copy->function;
    }
  }

  const jz_hir_function* pattern = generic->pattern;
  jz_hir_function* function;
  if (checker->is_pattern) {
    function = jz_check_new(checker, jz_hir_function, 1);
    function->name = pattern->name;
  } else {
    jz_name* type_args = jz_check_new_static(checker, jz_name, types.count);
    bool ok = generic->copy_count < JZ_MAX_COPIES;
    for (size_t i = 0; i < types.count && ok; ++i) {
      const char* text = jz_check_type_text(checker, types.items[i]);
      ok = text != NULL;
      type_args[i] = ok ? jz_check_new_name(checker, token, text) : (jz_name){0};
    }
    if (!ok) {
      if (!generic->has_errors) {
        jz_check_error(checker, token,
                       "`%s` is called with too many or too long types",
                       pattern->name);
      }
      generic->has_errors = true;
      return NULL;
    }
    const char* name =
      jz_check_copy_name(checker, pattern->name, type_args, types.count);
    function = jz_check_add_function(checker, name, generic->token);
    function->type_args = type_args;
    function->type_arg_count = types.count;
    function->types.items =
      jz_check_new_static(checker, const jz_type*, types.count);
    function->types.count = types.count;
    memcpy(function->types.items, types.items,
           types.count * sizeof(*types.items));
    if (pattern->external && strcmp(pattern->host_name, "json.decode") == 0) {
      jz_check_decoded(checker, token, types.items[0]);
    }

    jz_copy* copy = jz_check_new(checker, jz_copy, 1);
    *copy = (jz_copy){types, function, generic->copies};
    generic->copies = copy;
    ++generic->copy_count;
  }

  function->host_name = pattern->host_name;
  function->external = pattern->external;
  function->type =
    jz_check_replace(checker, pattern->type, generic->params, types);

  jz_type_list params = function->type->function.params;
  function->params = jz_check_new(checker, jz_variable, params.count);
  for (size_t i = 0; i < params.count; ++i) {
    function->params[i] = (jz_variable){
      .name = pattern->params[i].name,
      .type = params.items[i],
    };
  }

  if (generic->body && !checker->is_pattern) {
    jz_pending_body* body = jz_check_add_body(
      checker, function, generic->body, generic->self, false);
    body->module = generic->module;
    body->generic = generic;
    body->types = types;
  }

  return function;
}

static const jz_bound*
jz_find_bounds(const jz_checker* checker, const jz_type* type);

/* Checks that the types have the traits that a generic function needs */
static bool
jz_check_bounds(jz_checker* checker,
                const jz_token* token,
                const jz_generic* generic,
                jz_type_list types)
{
  bool ok = true;
  for (size_t i = 0; i < types.count; ++i) {
    const jz_bound* needed = generic->bounds[i];
    for (; needed; needed = needed->next) {
      const jz_bound* bound = jz_find_bounds(checker, types.items[i]);
      while (bound && bound->trait != needed->trait) {
        bound = bound->next;
      }
      if (!bound) {
        char text[JZ_TYPE_TEXT_MAX];
        jz_check_error(checker, token,
                       "`%s` needs a type with the trait `%s`, but %s doesn't "
                       "implement it",
                       generic->pattern->name, needed->trait->name,
                       jz_type_format(types.items[i], text, sizeof(text)));
        ok = false;
      }
    }
  }

  return ok;
}

/* What the first check found for a call, for the copies that come later */
static const jz_generic_call*
jz_find_generic_call(const jz_checker* checker, const jz_token* token)
{
  if (!checker->generic || checker->is_pattern) {
    return NULL;
  }

  const jz_generic_call* call = checker->generic->calls;
  while (call && call->token != token) {
    call = call->next;
  }

  return call;
}

/* Returns NULL after an error */
static const jz_hir_function*
jz_check_generic_call(jz_checker* checker,
                      const jz_ast_node* node,
                      const jz_token* token,
                      jz_generic* generic,
                      const jz_call_arg* args)
{
  jz_type_list types = jz_check_new_types(checker, generic->params.count);
  const jz_generic_call* known = jz_find_generic_call(checker, token);
  if (known) {
    for (size_t i = 0; i < types.count; ++i) {
      types.items[i] = jz_check_replace(checker, known->types.items[i],
                                        checker->generic->params,
                                        checker->types);
    }
  } else {
    const jz_ast_node* type_args = node->call.type_args;
    bool ok =
      type_args
        ? jz_check_type_args(checker, type_args, token, generic, types)
        : jz_check_infer_types(checker, token, generic, args, types);
    if (!ok || !jz_check_bounds(checker, token, generic, types)) {
      return NULL;
    }
  }

  if (checker->is_pattern) {
    jz_generic_call* call = jz_check_new(checker, jz_generic_call, 1);
    *call = (jz_generic_call){token, generic, types, checker->generic->calls};
    checker->generic->calls = call;
  }

  return jz_check_copy(checker, token, generic, types);
}

static const jz_bound*
jz_find_bounds(const jz_checker* checker, const jz_type* type)
{
  if (type->kind == JZ_TYPE_STRUCT) {
    return jz_struct_of(checker, type)->traits;
  }

  if (jz_is_number_type(type)) {
    return checker->number_bound;
  }

  const jz_generic* generic = checker->generic;
  for (size_t i = 0; generic && i < generic->params.count; ++i) {
    if (generic->params.items[i] == type) {
      return generic->bounds[i];
    }
  }

  return NULL;
}

/* Only for the first check of a body. The copies use the methods of structs */
static const jz_hir_function*
jz_find_bound_method(const jz_checker* checker,
                     const jz_type* type,
                     const jz_token* name)
{
  const jz_bound* bound = jz_find_bounds(checker, type);
  for (; bound; bound = bound->next) {
    const jz_method* method = bound->methods;
    for (; method; method = method->next) {
      if (method->name.id == name->ident.id) {
        return method->function;
      }
    }
  }

  return NULL;
}

static jz_expr*
jz_expr_new_call(jz_checker* checker,
                 const jz_token* token,
                 const jz_hir_function* function,
                 const jz_type* result)
{
  jz_expr* expr = jz_expr_new(checker, JZ_EXPR_CALL, token, result);
  expr->call.function = function;
  return expr;
}

/* The error is already reported, but the arguments can have more */
static jz_expr*
jz_check_bad_call(jz_checker* checker, const jz_ast_node* node)
{
  const jz_ast_node* item = node->call.args.first;
  for (; item; item = item->next) {
    const jz_ast_node* arg = item;
    if (jz_node_is(arg, JZ_RULE_NAMED_ARG)) {
      arg = jz_node_expression(arg);
    }
    jz_check_expr(checker, arg);
  }

  return jz_expr_error(checker, jz_node_token(node));
}

/*
 * The type of a constructor of a generic enum for these arguments. What they
 * don't tell stays unknown, until the value goes to a place with a type.
 * Returns NULL after an error.
 */
static const jz_type*
jz_check_variant_type(jz_checker* checker,
                      const jz_ast_node* node,
                      const jz_token* token,
                      const jz_generic* generic,
                      const jz_hir_function* constructor,
                      const jz_call_arg* args)
{
  jz_type_list params = constructor->type->function.params;
  jz_type_list types = jz_check_new_types(checker, generic->params.count);
  const jz_ast_node* type_args = node->call.type_args;
  if (type_args
      && !jz_check_type_args(checker, type_args, token, generic, types)) {
    return NULL;
  }

  for (int pass = 0; pass < 2 && !type_args; ++pass) {
    jz_type_list found = jz_check_new_types(checker, types.count);
    for (size_t i = 0; i < params.count; ++i) {
      if (jz_expr_failed(args[i].value)) {
        return NULL;
      }
      jz_check_infer(checker, generic, params.items[args[i].slot],
                     args[i].value->type, pass > 0, found);
    }
    for (size_t i = 0; i < types.count; ++i) {
      types.items[i] = types.items[i] ? types.items[i] : found.items[i];
    }
  }

  for (size_t i = 0; i < types.count; ++i) {
    if (!types.items[i]) {
      types.items[i] = &jz_type_unknown;
    } else if (types.items[i]->kind == JZ_TYPE_VOID) {
      jz_check_error(checker, token, "The type `%s` of `%s` can't be nothing",
                     generic->params.items[i]->param.text, constructor->name);
      return NULL;
    }
  }

  return jz_check_replace(checker, constructor->type, generic->params, types);
}

/* `Event.Hit(10)` */
static jz_expr*
jz_check_variant(jz_checker* checker,
                 const jz_ast_node* node,
                 const jz_enum_decl* decl)
{
  const jz_token* name = jz_node_token(node);
  size_t member;
  if (!jz_check_find_member(checker, decl->info, name, &member)) {
    return jz_check_bad_call(checker, node);
  }

  const jz_hir_function* constructor = decl->constructors[member];
  if (!constructor) {
    jz_check_error(checker, name, "`%s.%s` has no values, remove the `()`",
                   decl->info->name.text,
                   decl->info->members[member].name.text);
    return jz_check_bad_call(checker, node);
  }

  if (node->call.type_args && !decl->generic) {
    jz_check_error(checker, name, "`%s` is not generic", constructor->name);
  }

  const jz_type* type = constructor->type;
  size_t count = type->function.params.count;
  jz_call_arg* args = jz_check_new(checker, jz_call_arg, count);
  bool ok = jz_check_args(checker, node, name, constructor, count, args, 0);
  if (decl->generic) {
    type = ok ? jz_check_variant_type(checker, node, name, decl->generic,
                                      constructor, args)
              : NULL;
    if (!type) {
      return jz_expr_error(checker, name);
    }
  }

  jz_check_arg_types(checker, node, constructor, type, args, 0);
  jz_expr* expr =
    jz_expr_new(checker, JZ_EXPR_VARIANT, name, type->function.result);
  expr->call.function = constructor;
  expr->call.member = &decl->info->members[member];
  expr->call.args = args;
  expr->call.arg_count = count;
  return expr;
}

static bool
jz_check_has_value(jz_checker* checker,
                   const jz_token* token,
                   const jz_expr* expr);

/* `"{} of {}".format(a, b)`. The values go into one array of mixed types */
static jz_expr*
jz_check_format(jz_checker* checker,
                const jz_ast_node* node,
                const jz_token* token,
                const jz_hir_function* function,
                jz_expr* text)
{
  if (node->call.type_args) {
    jz_check_error(checker, token, "`format` is not generic");
    return jz_check_bad_call(checker, node);
  }

  size_t count = 0;
  const jz_ast_node* arg = node->call.args.first;
  for (; arg; arg = arg->next) {
    if (jz_node_is(arg, JZ_RULE_NAMED_ARG)) {
      jz_check_error(checker, jz_node_ident(arg),
                     "`format` has no named arguments");
      return jz_check_bad_call(checker, node);
    }
    ++count;
  }

  char error[128];
  if (text->kind == JZ_EXPR_STRING
      && !jz_format_check(text->string, strlen(text->string), count, error,
                          sizeof(error))) {
    jz_check_error(checker, token, "%s", error);
  }

  jz_collection_item* items = jz_check_new(checker, jz_collection_item, count);
  size_t i = 0;
  for (arg = node->call.args.first; arg; arg = arg->next) {
    items[i].value = jz_check_expr(checker, arg);
    jz_check_has_value(checker, jz_node_token(arg), items[i++].value);
  }

  const jz_type* type = function->type;
  jz_expr* values =
    jz_expr_new(checker, JZ_EXPR_ARRAY, token, type->function.params.items[1]);
  values->collection.items = items;
  values->collection.item_count = count;

  jz_call_arg* args = jz_check_new(checker, jz_call_arg, 2);
  args[0] = (jz_call_arg){.value = text, .slot = 0};
  args[1] = (jz_call_arg){.value = values, .slot = 1};
  jz_expr* expr =
    jz_expr_new_call(checker, token, function, type->function.result);
  expr->call.args = args;
  expr->call.arg_count = 2;
  return expr;
}

/* Some methods of arrays need certain items */
static bool
jz_check_items(jz_checker* checker,
               const jz_token* token,
               const jz_hir_function* function,
               const jz_type* type)
{
  const jz_type* item = type->kind == JZ_TYPE_ARRAY ? type->element : NULL;
  if (!item || item->kind == JZ_TYPE_STRING) {
    return true;
  }

  bool joins = strcmp(function->host_name, ".join") == 0;
  bool sorts = strcmp(function->host_name, ".sort") == 0;
  if (!joins && (!sorts || jz_is_number_type(item))) {
    return true;
  }

  char text[JZ_TYPE_TEXT_MAX];
  jz_type_format(type, text, sizeof(text));
  jz_check_error(checker, token,
                 joins ? "`join` needs an array of strings, not %s"
                       : "`sort` needs ints, floats or strings, use `sortBy` "
                         "for %s",
                 text);
  return false;
}

static jz_expr*
jz_check_call(jz_checker* checker, const jz_ast_node* node)
{
  const jz_ast_node* callee_node = node->call.callee;
  const jz_token* token = jz_node_token(callee_node);
  const jz_hir_function* function = NULL;
  jz_expr* callee = NULL;
  jz_expr* self = NULL;

  jz_path path;
  if (jz_find_path(checker, callee_node, &path)) {
    if (!jz_find_path_local(checker, path)) {
      const jz_symbol* symbol = jz_find_symbol(checker, JZ_SPACE_VALUES, path);
      if (!symbol && !path.package && jz_ident_is(token, "cast")) {
        return jz_check_cast(checker, node);
      }
      function = symbol && symbol->kind == JZ_SYMBOL_FUNCTION
                 ? symbol->function
                 : NULL;
    }
  } else if (callee_node->kind == JZ_AST_NODE_MEMBER) {
    const jz_enum_decl* decl =
      jz_check_enum_name(checker, callee_node->member.object);
    if (decl) {
      return jz_check_variant(checker, node, decl);
    }

    /* A copy keeps the methods of `T`, even if the real type has others */
    jz_expr* object = jz_check_expr(checker, callee_node->member.object);
    const jz_generic_call* known = jz_find_generic_call(checker, token);
    if (known) {
      function = known->generic->pattern;
      self = object;
    } else if (object->type->kind == JZ_TYPE_PARAM) {
      function = jz_find_bound_method(checker, object->type, token);
      self = object;
    } else if (object->type->kind == JZ_TYPE_STRUCT) {
      const jz_method* method =
        jz_find_method(jz_struct_of(checker, object->type), token);
      if (method) {
        function = method->function;
        self = object;
      }
    }
    if (!function) {
      function = jz_find_builtin_method(checker, object->type, token);
      self = function ? object : NULL;
      if (function && strcmp(function->host_name, ".format") == 0) {
        return jz_check_format(checker, node, token, function, object);
      }
      if (function && !jz_check_items(checker, token, function, object->type)) {
        return jz_check_bad_call(checker, node);
      }
    }
    if (!function) {
      size_t field;
      if (jz_expr_failed(object) || object->type->kind == JZ_TYPE_OPTIONAL
          || (object->type->kind == JZ_TYPE_STRUCT
              && jz_find_field(object->type->struct_info, token, &field))) {
        callee = jz_check_field_of(checker, object, token, true);
      } else if (object->type->kind == JZ_TYPE_PARAM) {
        jz_check_error(checker, token,
                       "%s has no method `%.*s`, it needs a trait like in "
                       "`<%s: Trait>`",
                       object->type->param.text, jz_ident_args(token),
                       object->type->param.text);
        callee = jz_expr_error(checker, token);
      } else {
        char text[JZ_TYPE_TEXT_MAX];
        jz_check_error(checker, token, "%s has no method `%.*s`",
                       jz_type_format(object->type, text, sizeof(text)),
                       jz_ident_args(token));
        callee = jz_expr_error(checker, token);
      }
    }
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
    return jz_check_bad_call(checker, node);
  }

  jz_generic* generic = function ? function->generic : NULL;
  if (node->call.type_args && !generic) {
    jz_check_error(checker, token, "`%.*s` is not generic",
                   jz_ident_args(token));
    return jz_check_bad_call(checker, node);
  }

  size_t count = type->function.params.count;
  jz_call_arg* args = jz_check_new(checker, jz_call_arg, count);
  if (self) {
    args[0] = (jz_call_arg){.value = self, .slot = 0};
  }

  bool ok = jz_check_args(checker, node, token, function, count, args,
                          self ? 1 : 0);
  if (generic) {
    function = ok ? jz_check_generic_call(checker, node, token, generic, args)
                  : NULL;
    if (!function) {
      return jz_expr_error(checker, token);
    }
    type = function->type;
  }

  jz_check_arg_types(checker, node, function, type, args, self ? 1 : 0);
  jz_expr* expr =
    jz_expr_new_call(checker, token, function, type->function.result);
  expr->call.callee = callee;
  expr->call.args = args;
  expr->call.arg_count = count;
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
  const jz_field_default* source = &decl->defaults[field];
  if (!source->function) {
    return jz_check_expr(checker, source->value);
  }

  return jz_expr_new_call(checker, token, source->function,
                          decl->info->fields.items[field].type);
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
  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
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
    type = type->struct_info->fields.items[field].type;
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
  const jz_ast_node* type_node = jz_node_child(node, JZ_RULE_PATH);
  const jz_token* name = jz_node_ident(type_node);
  const jz_type* type = jz_check_named_type(checker, type_node, NULL);
  if (type->kind != JZ_TYPE_STRUCT
      || type->struct_info->kind == JZ_STRUCT_EXTERNAL) {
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
    jz_check_new(checker, jz_field_init, given_count + info->fields.count);
  size_t init_count = 0;
  bool* ready = jz_check_new(checker, bool, info->fields.count);
  bool* whole = jz_check_new(checker, bool, info->fields.count);
  bool ok = true;

  bool first = true;
  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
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
      memset(ready, true, info->fields.count * sizeof(bool));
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

  size_t default_count = expr->structure.base ? 0 : info->fields.count;
  for (size_t i = 0; i < default_count; ++i) {
    if (!whole[i] && decl->defaults[i].value) {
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
  for (child = node->children.first; child; child = child->next) {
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
                     info->fields.items[init.path[0]].name.text);
      ok = false;
    }

    ready[init.path[0]] = true;
    given[count++] = init;
  }

  for (size_t i = 0; i < info->fields.count && ok; ++i) {
    if (!ready[i]) {
      jz_check_error(checker, name, "The field `%s` is missing",
                     info->fields.items[i].name.text);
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
  bool ok = jz_type_join(checker->types_table, *type, other, &joined);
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

  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    count += child->kind != JZ_AST_NODE_TOKEN;
  }
  items = jz_check_new(checker, jz_collection_item, count);

  bool ok = true;
  bool only_spreads = true;
  bool dict = node->rule != JZ_RULE_ARRAY;
  size_t i = 0;
  for (child = node->children.first; child; child = child->next) {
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
  for (child = node->children.first; child; child = child->next) {
    if (child->kind == JZ_AST_NODE_TOKEN) {
      continue;
    }

    const jz_token* item_token = jz_node_token(child);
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
      checker, dict ? jz_type_dict(checker->types_table, key, element)
                    : jz_type_array(checker->types_table, element));
  }

  jz_expr* expr =
    jz_expr_new(checker, dict ? JZ_EXPR_DICT : JZ_EXPR_ARRAY, token, type);
  expr->collection.items = items;
  expr->collection.item_count = count;
  return expr;
}

static jz_type_list
jz_check_params(jz_checker* checker,
                const jz_ast_node* node,
                const jz_type* self,
                jz_variable** out);

static jz_hir_function*
jz_check_add_function(jz_checker* checker,
                      const char* name,
                      const jz_token* token);

static jz_stmt*
jz_stmt_new(jz_checker* checker, jz_stmt_kind kind, const jz_token* token);

static jz_stmt*
jz_stmt_new_return(jz_checker* checker, const jz_token* token, jz_expr* value);

static jz_stmt*
jz_check_statements(jz_checker* checker, const jz_ast_node* node);

static bool
jz_always_returns(const jz_stmt* stmt);

static jz_expr*
jz_check_match_expr(jz_checker* checker,
                    const jz_ast_node* node,
                    bool can_leave);

/*
 * The whole value of a statement. Nothing else is being computed, so an arm of
 * a `match` can leave with `return`, `break` or `continue`.
 */
static jz_expr*
jz_check_value(jz_checker* checker, const jz_ast_node* node)
{
  const jz_ast_node* inner = jz_node_ungroup(node);
  return jz_node_is(inner, JZ_RULE_MATCH)
         ? jz_check_match_expr(checker, inner, true)
         : jz_check_expr(checker, node);
}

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
  bool ok = jz_type_join(checker->types_table, closure->result, type, &joined);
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
    jz_expr* value = jz_check_value(checker, node);
    function->body = jz_stmt_new_return(checker, token, value);
    jz_check_closure_result(checker, token, value->type);
  } else {
    function->body = jz_check_statements(checker, node);
    if (!closure->result) {
      closure->result = &jz_type_void;
    } else if (closure->result->kind != JZ_TYPE_VOID
               && !jz_always_returns(function->body)) {
      jz_check_error(checker, node->children.last->token,
                     "The closure must return a value on every path");
    }
  }

  if (!jz_type_is_known(closure->result)) {
    char text[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, closure->result_token,
                   "The type of %s is not known here, add one with `cast`",
                   jz_type_format(closure->result, text, sizeof(text)));
    closure->result = &jz_type_error;
  }
}

/* It becomes a function whose captured values follow its parameters */
static jz_expr*
jz_check_closure(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* token = jz_node_token(node);
  jz_variable* params;
  jz_type_list types = jz_check_params(checker, node, NULL, &params);
  jz_hir_function* function = jz_check_add_function(checker, "closure", token);
  function->params = params;
  function->is_closure = true;

  jz_closure closure = {
    .parent = checker->closure,
    .facts = checker->state.facts,
  };
  closure.last_capture = &closure.captures;
  jz_scope outside = {.parent = checker->scope, .closure = &closure};
  jz_scope scope = {.parent = &outside};
  bool ok = true;
  for (size_t i = 0; i < types.count; ++i) {
    ok &= types.items[i]->kind != JZ_TYPE_ERROR;
    jz_check_bind(checker, &scope, &params[i]);
  }

  /*
   * The body runs later, so the code around it doesn't matter there. Only the
   * facts do, because the closure has copies of the variables.
   */
  jz_closure* parent = checker->closure;
  jz_match* matches = checker->matches;
  int loop_depth = checker->loop_depth;
  jz_state state = checker->state;
  jz_state* loop_exit = checker->loop_exit;
  checker->state.is_dead = false;
  checker->closure = &closure;
  checker->matches = NULL;
  checker->loop_depth = 0;
  checker->scope = &scope;
  jz_check_closure_body(checker, jz_node_expression(node), function);
  function->matches = checker->matches;
  checker->scope = outside.parent;
  checker->loop_depth = loop_depth;
  checker->loop_exit = loop_exit;
  checker->state = state;
  checker->matches = matches;
  checker->closure = parent;

  function->type = jz_check_require(
    checker,
    jz_type_function(checker->types_table, types, closure.result));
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
  function->captures =
    jz_check_new(checker, jz_variable*, closure.capture_count);
  const jz_capture* capture = closure.captures;
  for (; capture; capture = capture->next) {
    expr->closure.captures[function->capture_count] = jz_expr_new_variable(
      checker, token, capture->source, capture->source->type);
    function->captures[function->capture_count++] = capture->local;
  }
  return expr;
}

static jz_expr*
jz_check_match_expr(jz_checker* checker,
                    const jz_ast_node* node,
                    bool can_leave);

static jz_expr*
jz_check_expr(jz_checker* checker, const jz_ast_node* node)
{
  jz_outcome outcome;
  switch (node->kind) {
    case JZ_AST_NODE_BINARY:
    case JZ_AST_NODE_UNARY:
      return jz_check_outcome(checker, node, &outcome);
    case JZ_AST_NODE_MEMBER:
      return jz_check_member(checker, node, true);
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
      return jz_check_name_expr(
        checker, (jz_path){.name = jz_node_ident(node)}, true);
    case JZ_RULE_GROUP:
      return jz_check_expr(checker, jz_node_expression(node));
    case JZ_RULE_STRUCT_LITERAL:
      return jz_check_struct_literal(checker, node);
    case JZ_RULE_CLOSURE:
      return jz_check_closure(checker, node);
    case JZ_RULE_MATCH:
      return jz_check_match_expr(checker, node, false);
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

/*
 * Every arm of a `match` returns on its own, which allows tail calls. The type
 * of the function already says that the result is an optional.
 */
static jz_stmt*
jz_stmt_new_return(jz_checker* checker, const jz_token* token, jz_expr* value)
{
  while (value && value->kind == JZ_EXPR_WIDEN) {
    value = value->operand;
  }

  if (!value || value->kind != JZ_EXPR_MATCH) {
    jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_RETURN, token);
    stmt->value = value;
    return stmt;
  }

  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_MATCH, token);
  stmt->match = value->match;
  for (size_t i = 0; i < stmt->match->arm_count; ++i) {
    jz_match_arm* arm = &stmt->match->arms[i];
    if (arm->value) {
      arm->body = jz_stmt_new_return(checker, token, arm->value);
      arm->body->line = arm->line;
      arm->value = NULL;
    }
  }
  return stmt;
}

static jz_variable*
jz_check_declare_local(jz_checker* checker,
                       const jz_token* name,
                       const jz_type* type)
{
  jz_check_not_builtin(checker, name);
  if (jz_find_local_in(checker->scope, name)) {
    jz_check_error(checker, name, "`%.*s` is already declared in this block",
                   jz_ident_args(name));
  }

  jz_variable* local = jz_check_new(checker, jz_variable, 1);
  local->name = jz_check_name(checker, name);
  local->type = type;

  jz_check_bind(checker, checker->scope, local);
  return local;
}

static jz_variable*
jz_check_declare_global(jz_checker* checker,
                        const jz_token* name,
                        const jz_type* type)
{
  jz_check_not_builtin(checker, name);
  if (jz_is_declared(checker, JZ_SPACE_VALUES, name)) {
    jz_check_error(checker, name, "`%.*s` is already declared",
                   jz_ident_args(name));
  }

  jz_variable* global = jz_check_new(checker, jz_variable, 1);
  *global = (jz_variable){
    .name = jz_check_name(checker, name),
    .type = type,
    .index = (uint32_t)checker->global_count,
    .flags = JZ_VARIABLE_GLOBAL,
  };
  checker->global_count += jz_type_width(type);
  jz_check_add_symbol(checker, JZ_SYMBOL_GLOBAL, name)->global = global;
  return global;
}

static jz_stmt*
jz_check_let(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* name = jz_node_ident(node);
  const jz_ast_node* value_node = jz_node_expression(node);
  const jz_token* token = jz_node_token(value_node);
  jz_expr* value = jz_check_value(checker, value_node);

  const jz_type* type = value->type;
  const jz_ast_node* annotation = jz_node_child(node, JZ_RULE_TYPE_ANNOTATION);
  bool ok = jz_check_has_value(checker, token, value);
  if (annotation) {
    type = jz_check_type(checker, jz_node_child(annotation, JZ_RULE_TYPE));
    char what[128];
    jz_utf8_format(what, sizeof(what), "The value of `%.*s`",
                   jz_ident_args(name));
    if (ok) {
      jz_check_assignable(checker, token, value->type, type, what);
    }
  } else if (!ok) {
    type = &jz_type_error;
  } else if (!jz_type_is_known(type)) {
    char text[JZ_TYPE_TEXT_MAX];
    char hint[JZ_TYPE_TEXT_MAX];
    jz_type_format(type, text, sizeof(text));
    bool is_enum = type->kind == JZ_TYPE_ENUM;
    jz_utf8_format(hint, sizeof(hint), "%s%s",
                   is_enum ? type->enum_info->name.text : "",
                   is_enum && type->enum_args.count > 1 ? "<int, string>"
                   : is_enum                            ? "<int>"
                   : type->kind == JZ_TYPE_NULL         ? "?int"
                   : type->kind == JZ_TYPE_EMPTY_DICT   ? "[string: int]"
                                                        : "[int]");
    jz_check_error(checker, token,
                   "The type of %s is not known here, add one like in "
                   "`let %.*s: %s`",
                   text, jz_ident_args(name), hint);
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
                   jz_path path,
                   const jz_type* type)
{
  const jz_token* name = path.name;
  const jz_token* op = node->children.first->next->token;
  const jz_ast_node* value_node = jz_node_expression(node);

  /* a += b is a = a + (b) */
  jz_expr* value;
  if (op->punct == JZ_TOKEN_PUNCT_EQUAL) {
    value = jz_check_value(checker, value_node);
  } else {
    jz_expr* old = jz_check_name_expr(checker, path, true);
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

/* Forgets the facts about all variables with a name, and about their fields */
static void
jz_check_forget(jz_checker* checker, const jz_token* name)
{
  const jz_fact* facts = checker->state.facts;
  checker->state.facts = NULL;
  for (const jz_fact* fact = facts; fact; fact = fact->next) {
    if (jz_place_variable(fact->place)->name.id != name->ident.id) {
      jz_fact* copy = jz_check_new(checker, jz_fact, 1);
      *copy = *fact;
      copy->next = checker->state.facts;
      checker->state.facts = copy;
    }
  }
}

/* An assignment decides whether the variable can be null after it */
static void
jz_check_assigned(jz_checker* checker,
                  const jz_token* name,
                  jz_variable* variable,
                  const jz_expr* value)
{
  variable->flags |= JZ_VARIABLE_ASSIGNED;
  jz_check_forget(checker, name);
  jz_type_kind kind = value->type->kind;
  if (kind != JZ_TYPE_OPTIONAL && kind != JZ_TYPE_NULL
      && jz_type_assignable(value->type, variable->type)
      && !jz_expr_failed(value)) {
    jz_check_remember(checker, &checker->state,
                      jz_expr_new_variable(checker, name, variable,
                                           variable->type));
  }
}

/* Whether an arm of a `match` has a block, which leaves the statement */
static bool
jz_can_leave(const jz_expr* value)
{
  if (value->kind != JZ_EXPR_MATCH) {
    return false;
  }

  for (size_t i = 0; i < value->match->arm_count; ++i) {
    const jz_match_arm* arm = &value->match->arms[i];
    if (!arm->value || jz_can_leave(arm->value)) {
      return true;
    }
  }

  return false;
}

static jz_stmt*
jz_check_assign_global(jz_checker* checker,
                       const jz_ast_node* node,
                       jz_path path,
                       jz_variable* global)
{
  jz_global_assignment assignment = {.global = global};
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_ASSIGN_GLOBAL, path.name);
  checker->assignment = &assignment;
  stmt->value = jz_check_new_value(checker, node, path, global->type);
  checker->assignment = NULL;
  stmt->global = global;
  jz_check_assigned(checker, path.name, global, stmt->value);

  /* The global has to keep its value when an arm leaves */
  if (assignment.reads && !jz_can_leave(stmt->value)) {
    stmt->local = jz_check_new(checker, jz_variable, 1);
    stmt->local->name = global->name;
    stmt->local->type = global->type;
    jz_global_read* read = assignment.reads;
    for (; read; read = read->next) {
      read->expr->kind = JZ_EXPR_LOCAL;
      read->expr->variable = stmt->local;
      read->expr->is_last_use = false;
    }
  }

  return stmt;
}

static jz_stmt*
jz_check_assignment(jz_checker* checker, const jz_ast_node* node)
{
  const jz_ast_node* target = jz_node_child(node, JZ_RULE_PATH);
  const jz_ast_node* tail = jz_node_child(target, JZ_RULE_PATH_TAIL);
  jz_path path = {.name = jz_node_ident(target)};
  if (tail) {
    path.prefix = path.name;
    path.package = jz_find_visible_package(checker, path.name);
    path.name = jz_node_ident(tail);
    if (!path.package || jz_node_count(target, JZ_RULE_PATH_TAIL) > 1) {
      jz_check_error(checker, path.name,
                     "Fields can't be assigned, use a copy with changes like "
                     "in `player = Player { ..player, hp: 1 }`");
      jz_stmt* stmt =
        jz_stmt_new(checker, JZ_STMT_ASSIGN_LOCAL, jz_node_ident(target));
      stmt->value = jz_check_expr(checker, jz_node_expression(node));
      return stmt;
    }
  }

  const jz_token* name = path.name;
  jz_variable* local = jz_find_variable(checker, path);
  bool is_global = local && local->flags & JZ_VARIABLE_GLOBAL;
  if (is_global && !jz_is_in_function(checker)) {
    return jz_check_assign_global(checker, node, path, local);
  }

  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_ASSIGN_LOCAL, name);
  if (local && !is_global) {
    if (local->flags & JZ_VARIABLE_CAPTURED) {
      jz_check_error(checker, name,
                     "The closure can't assign to `%s`, it only has a copy",
                     local->name.text);
    }
    stmt->local = local;
    stmt->value = jz_check_new_value(checker, node, path, local->type);
    jz_check_assigned(checker, name, local, stmt->value);
    return stmt;
  }

  if (jz_find_function(checker, path)) {
    jz_check_error(checker, name, "`%.*s` is a function, not a variable",
                   jz_ident_args(name));
  } else {
    jz_check_name_expr(checker, path, true); /* Reports what is wrong */
  }

  stmt->value = jz_check_expr(checker, jz_node_expression(node));
  return stmt;
}

static jz_stmt*
jz_check_return(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* token = jz_node_token(node);
  const jz_ast_node* value_node = jz_node_expression(node);
  jz_expr* value = value_node ? jz_check_value(checker, value_node) : NULL;
  jz_stmt* stmt = jz_stmt_new_return(checker, token, value);

  if (checker->closure) {
    const jz_type* type = value ? value->type : &jz_type_void;
    token = value ? jz_node_token(value_node) : token;
    if (value && !jz_check_has_value(checker, token, value)) {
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
    jz_check_assignable(checker, jz_node_token(value_node), value->type,
                        checker->result, "The returned value");
  }

  checker->state.is_dead = true;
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
jz_check_condition(jz_checker* checker,
                   const jz_ast_node* node,
                   jz_outcome* out)
{
  jz_expr* condition = jz_check_outcome(checker, node, out);
  jz_check_assignable(checker, jz_node_token(node), condition->type,
                      &jz_type_bool, "The condition");
  return condition;
}

static const jz_ast_node*
jz_node_condition(const jz_ast_node* node)
{
  const jz_ast_node* child = node->children.first;
  while (child->kind == JZ_AST_NODE_TOKEN
         || jz_node_is(child, JZ_RULE_FOR_ITEM)) {
    child = child->next;
  }

  return child;
}

static jz_stmt*
jz_check_if(jz_checker* checker, const jz_ast_node* node)
{
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_IF, jz_node_token(node));
  jz_outcome outcome;
  stmt->value =
    jz_check_condition(checker, jz_node_condition(node), &outcome);
  checker->state = outcome.yes;
  stmt->body = jz_check_block(checker, jz_node_child(node, JZ_RULE_BLOCK));
  jz_state after_body = checker->state;
  checker->state = outcome.no;

  const jz_ast_node* otherwise = jz_node_child(node, JZ_RULE_ELSE);
  if (otherwise) {
    const jz_ast_node* branch = jz_node_expression(otherwise);
    stmt->otherwise = branch->rule == JZ_RULE_IF
                      ? jz_check_if(checker, branch)
                      : jz_check_block(checker, branch);
  }

  checker->state = jz_check_join(checker, after_body, checker->state);
  return stmt;
}

static void
jz_check_find_assigned(jz_checker* checker,
                       const jz_ast_node* node,
                       const jz_name_node* locals,
                       const jz_name_node** out);

static void
jz_check_find_all_assigned(jz_checker* checker,
                           const jz_ast_nodes* nodes,
                           const jz_name_node* locals,
                           const jz_name_node** out)
{
  const jz_ast_node* child = nodes->first;
  for (; child; child = child->next) {
    jz_check_find_assigned(checker, child, locals, out);
  }
}

static const jz_name_node*
jz_check_add_name(jz_checker* checker,
                  const jz_token* token,
                  const jz_name_node* next)
{
  jz_name_node* name = jz_check_new(checker, jz_name_node, 1);
  *name = (jz_name_node){token, next};
  return name;
}

/* Skips the locals that are declared inside the node */
static void
jz_check_find_assigned(jz_checker* checker,
                       const jz_ast_node* node,
                       const jz_name_node* locals,
                       const jz_name_node** out)
{
  switch (node->kind) {
    case JZ_AST_NODE_TOKEN:
      return;
    case JZ_AST_NODE_BINARY:
      jz_check_find_assigned(checker, node->binary.lhs, locals, out);
      jz_check_find_assigned(checker, node->binary.rhs, locals, out);
      return;
    case JZ_AST_NODE_UNARY:
      jz_check_find_assigned(checker, node->unary.operand, locals, out);
      return;
    case JZ_AST_NODE_MEMBER:
      jz_check_find_assigned(checker, node->member.object, locals, out);
      return;
    case JZ_AST_NODE_INDEX:
      jz_check_find_assigned(checker, node->index.object, locals, out);
      jz_check_find_assigned(checker, node->index.index, locals, out);
      return;
    case JZ_AST_NODE_CALL:
      jz_check_find_assigned(checker, node->call.callee, locals, out);
      jz_check_find_all_assigned(checker, &node->call.args, locals,
                                 out);
      return;
    case JZ_AST_NODE_RULE:
      break;
  }

  switch (node->rule) {
    case JZ_RULE_BLOCK: {
      const jz_ast_node* child = node->children.first;
      for (; child; child = child->next) {
        jz_check_find_assigned(checker, child, locals, out);
        if (!jz_node_is(child, JZ_RULE_STATEMENT)) {
          continue;
        }
        const jz_ast_node* stmt = jz_node_first(child);
        if (stmt->rule == JZ_RULE_LET) {
          locals = jz_check_add_name(checker, jz_node_ident(stmt), locals);
        }
      }
      return;
    }
    case JZ_RULE_ASSIGNMENT: {
      const jz_ast_node* path = jz_node_child(node, JZ_RULE_PATH);
      const jz_ast_node* tail = jz_node_child(path, JZ_RULE_PATH_TAIL);
      const jz_token* name = jz_node_ident(tail ? tail : path);
      const jz_name_node* local = tail ? NULL : locals;
      while (local && name->ident.id != local->token->ident.id) {
        local = local->next;
      }
      if (!local) {
        *out = jz_check_add_name(checker, name, *out);
      }
      break;
    }
    case JZ_RULE_CLOSURE:
      return; /* It can only assign to its own locals */
    case JZ_RULE_FOR:
      jz_check_find_assigned(checker, jz_node_condition(node), locals,
                             out);
      locals = jz_check_add_name(checker, jz_node_ident(node), locals);
      if (jz_node_child(node, JZ_RULE_FOR_ITEM)) {
        const jz_ast_node* item = jz_node_child(node, JZ_RULE_FOR_ITEM);
        locals = jz_check_add_name(checker, jz_node_ident(item), locals);
      }
      jz_check_find_assigned(checker, jz_node_child(node, JZ_RULE_BLOCK),
                             locals, out);
      return;
    case JZ_RULE_ARM: {
      const jz_ast_node* values = jz_node_child(
        jz_node_child(node, JZ_RULE_PATTERN), JZ_RULE_PATTERN_VALUES);
      if (values) {
        const jz_ast_node* child = values->children.first;
        for (; child; child = child->next) {
          if (jz_node_is_ident(child)) {
            locals = jz_check_add_name(checker, child->token, locals);
          }
        }
      }
      break;
    }
    default:
      break;
  }

  jz_check_find_all_assigned(checker, &node->children, locals, out);
}

/* The body of a loop can run before any other part of it */
static void
jz_check_forget_assigned(jz_checker* checker, const jz_ast_node* loop)
{
  if (!checker->state.facts) {
    return;
  }

  const jz_name_node* names = NULL;
  jz_check_find_assigned(checker, loop, NULL, &names);
  for (; names; names = names->next) {
    jz_check_forget(checker, names->token);
  }
}

/* Finds what is known after a `break` */
static jz_stmt*
jz_check_loop_body(jz_checker* checker, const jz_ast_node* loop, jz_state* exit)
{
  jz_state* outer = checker->loop_exit;
  *exit = (jz_state){.is_dead = true};
  checker->loop_exit = exit;
  ++checker->loop_depth;
  jz_stmt* body = jz_check_block(checker, jz_node_child(loop, JZ_RULE_BLOCK));
  --checker->loop_depth;
  checker->loop_exit = outer;
  return body;
}

static jz_stmt*
jz_check_while(jz_checker* checker, const jz_ast_node* node)
{
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_WHILE, jz_node_token(node));
  jz_check_forget_assigned(checker, node);
  jz_outcome outcome;
  stmt->value =
    jz_check_condition(checker, jz_node_condition(node), &outcome);

  jz_state exit;
  checker->state = outcome.yes;
  stmt->body = jz_check_loop_body(checker, node, &exit);
  checker->state = jz_check_join(checker, outcome.no, exit);
  return stmt;
}

static jz_stmt*
jz_check_for(jz_checker* checker, const jz_ast_node* node)
{
  const jz_ast_node* items_node = jz_node_condition(node);
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_FOR, jz_node_token(node));
  stmt->value = jz_check_expr(checker, items_node);

  const jz_ast_node* second = jz_node_child(node, JZ_RULE_FOR_ITEM);
  const jz_type* element = &jz_type_error;
  const jz_type* key = NULL;
  const jz_type* type = stmt->value->type;
  if (type->kind == JZ_TYPE_ARRAY && jz_type_is_known(type)) {
    element = type->element;
  } else if (type->kind == JZ_TYPE_DICT && jz_type_is_known(type)) {
    element = type->dict.value;
    key = type->dict.key;
    if (!second) {
      jz_check_error(checker, jz_node_ident(node),
                     "A dictionary has two names in `for`, like in "
                     "`for key, value in ...`");
    }
  } else if (type->kind != JZ_TYPE_ERROR) {
    char text[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, jz_node_token(items_node),
                   "`for` needs an array or a dictionary, not %s",
                   jz_type_format(type, text, sizeof(text)));
  }

  jz_check_forget_assigned(checker, node);
  jz_state state = checker->state;
  jz_state exit;
  jz_scope scope = {.parent = checker->scope};
  checker->scope = &scope;
  const jz_token* name = jz_node_ident(node);
  if (second) {
    jz_variable* first =
      jz_check_declare_local(checker, name, key ? key : &jz_type_int);
    stmt->key = key ? first : NULL;
    stmt->index = key ? NULL : first;
    name = jz_node_ident(second);
  }
  stmt->local = jz_check_declare_local(checker, name, element);
  stmt->body = jz_check_loop_body(checker, node, &exit);
  checker->scope = scope.parent;
  checker->state = state; /* There can be nothing in it */
  return stmt;
}

/* What the arms of a match have handled so far */
typedef struct
{
  const jz_type* type; /* Without `?`, or NULL when it has an error */
  bool is_optional;
  bool has_wildcard;
  bool has_null;
  size_t count; /* Of the members, or of the two bools. 0 if there is no end */
  bool* has;
} jz_handled;

static bool
jz_is_all_handled(const jz_handled* handled)
{
  for (size_t i = 0; i < handled->count; ++i) {
    if (!handled->has[i]) {
      return false;
    }
  }

  bool has_end = handled->type->kind == JZ_TYPE_ENUM
              || handled->type->kind == JZ_TYPE_BOOL;
  return has_end && (handled->has_null || !handled->is_optional);
}

static void
jz_check_all_handled(jz_checker* checker,
                     const jz_token* token,
                     const jz_handled* handled)
{
  if (!handled->type || handled->has_wildcard || jz_is_all_handled(handled)) {
    return;
  }

  bool is_enum = handled->type->kind == JZ_TYPE_ENUM;
  if (!is_enum && handled->type->kind != JZ_TYPE_BOOL) {
    char text[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, token,
                   "`match` doesn't handle every %s, add an arm for `_`",
                   jz_type_format(handled->type, text, sizeof(text)));
    return;
  }

  char names[256] = "";
  size_t used = 0;
  for (size_t i = 0; i < handled->count; ++i) {
    if (!handled->has[i]) {
      used += jz_utf8_format(
        names + used, sizeof(names) - used, "%s`%s`", used > 0 ? ", " : "",
        is_enum ? handled->type->enum_info->members[i].name.text
        : i > 0 ? "true"
                : "false");
    }
  }
  if (handled->is_optional && !handled->has_null) {
    jz_utf8_format(names + used, sizeof(names) - used, "%s`null`",
                   used > 0 ? ", " : "");
  }
  jz_check_error(checker, token, "`match` doesn't handle %s", names);
}

static bool
jz_is_same_literal(const jz_expr* a, const jz_expr* b)
{
  if (a->kind != b->kind) {
    return false;
  }

  switch (a->kind) {
    case JZ_EXPR_INT:
      return a->i32 == b->i32;
    case JZ_EXPR_FLOAT:
      return a->f32 == b->f32;
    case JZ_EXPR_STRING:
      return strcmp(a->string, b->string) == 0;
    default:
      return a->boolean == b->boolean;
  }
}

/* A pattern like `1` or `"a"`. The arm is the last one of the match so far */
static void
jz_check_pattern_literal(jz_checker* checker,
                         const jz_ast_node* node,
                         const jz_match* match,
                         jz_handled* handled,
                         jz_match_arm* arm)
{
  const jz_token* token = jz_node_token(node);
  char text[JZ_TYPE_TEXT_MAX];
  jz_type_format(handled->type, text, sizeof(text));
  if (handled->type->kind == JZ_TYPE_ENUM) {
    jz_check_error(checker, token, "A pattern for %s is one of its members",
                   text);
    return;
  }

  jz_expr* literal = jz_check_expr(checker, node);
  if (!jz_check_assignable(checker, token, literal->type, handled->type,
                           "The pattern")) {
    return;
  }

  arm->literal = literal;
  if (literal->kind == JZ_EXPR_BOOL) {
    handled->has[literal->boolean] = true;
  }
  for (const jz_match_arm* other = match->arms; other < arm; ++other) {
    if (other->literal && jz_is_same_literal(other->literal, literal)) {
      bool is_negative = node->kind == JZ_AST_NODE_UNARY;
      const jz_token* value =
        is_negative ? jz_node_token(node->unary.operand) : token;
      char spelling[128];
      jz_check_error(checker, token, "`%s%s` is already handled",
                     is_negative ? "-" : "",
                     jz_token_spell(value, spelling, sizeof(spelling)));
      return;
    }
  }
}

/* Returns the member, or NULL for other patterns and errors */
static const jz_enum_member*
jz_check_pattern(jz_checker* checker,
                 const jz_ast_node* pattern,
                 const jz_match* match,
                 jz_handled* handled,
                 jz_match_arm* arm)
{
  const jz_ast_node* node = pattern->children.first;
  const jz_token* token = jz_node_token(pattern);
  bool is_literal = !jz_node_is_ident(node);
  bool is_null = is_literal && jz_node_is_null(node);
  bool is_wildcard = !is_literal && jz_ident_is(token, "_");
  arm->kind = is_wildcard ? JZ_PATTERN_WILDCARD
            : is_null     ? JZ_PATTERN_NULL
            : is_literal  ? JZ_PATTERN_VALUE
                          : JZ_PATTERN_MEMBER;
  if (!handled->type) {
    return NULL;
  }

  if (handled->has_wildcard) {
    jz_check_error(checker, token, "Nothing can come after `_`");
    return NULL;
  }

  if (is_wildcard) {
    if (jz_is_all_handled(handled)) {
      jz_check_error(checker, token, "`_` is never reached");
    }
    handled->has_wildcard = true;
    return NULL;
  }

  char text[JZ_TYPE_TEXT_MAX];
  if (is_null) {
    if (!handled->is_optional) {
      jz_check_error(checker, token, "%s is never null",
                     jz_type_format(handled->type, text, sizeof(text)));
    } else if (handled->has_null) {
      jz_check_error(checker, token, "`null` is already handled");
    }
    handled->has_null = true;
    return NULL;
  }

  if (is_literal) {
    jz_check_pattern_literal(checker, node, match, handled, arm);
    return NULL;
  }

  if (handled->type->kind != JZ_TYPE_ENUM) {
    jz_check_error(checker, token,
                   "A pattern for %s is a value like %s, or `_`",
                   jz_type_format(handled->type, text, sizeof(text)),
                   handled->type->kind == JZ_TYPE_STRING  ? "`\"text\"`"
                   : handled->type->kind == JZ_TYPE_BOOL  ? "`true`"
                   : handled->type->kind == JZ_TYPE_FLOAT ? "`1.5`"
                                                          : "`1`");
    return NULL;
  }

  const jz_enum_info* info = handled->type->enum_info;
  size_t member;
  if (!jz_check_find_member(checker, info, token, &member)) {
    return NULL;
  }

  arm->member = &info->members[member];
  if (handled->has[member]) {
    jz_check_error(checker, token, "`%s` is already handled",
                   arm->member->name.text);
  }
  handled->has[member] = true;
  return arm->member;
}

/* Declares the locals of a pattern like `Hit(amount, _)` */
static void
jz_check_pattern_values(jz_checker* checker,
                        const jz_ast_node* pattern,
                        const jz_type* subject,
                        const jz_enum_member* member,
                        jz_match_arm* arm)
{
  const jz_token* token = jz_node_token(pattern);
  const jz_ast_node* values = jz_node_child(pattern, JZ_RULE_PATTERN_VALUES);
  size_t expected = member ? member->values.count : 0;
  size_t count = 0;
  arm->locals = jz_check_new(checker, jz_variable*, expected);

  if (values) {
    const jz_ast_node* child = values->children.first;
    for (; child; child = child->next) {
      if (!jz_node_is_ident(child)) {
        continue;
      }

      const jz_token* name = child->token;
      size_t i = count++;
      if (jz_ident_is(name, "_")) {
        continue;
      }

      const jz_type* type =
        i < expected ? jz_check_replace(checker, member->values.items[i].type,
                                        member->info->params,
                                        subject->enum_args)
                     : &jz_type_error;
      jz_variable* local = jz_check_declare_local(checker, name, type);
      if (i < expected) {
        arm->locals[i] = local;
      }
    }
  }

  if (arm->kind != JZ_PATTERN_MEMBER) {
    if (values) {
      jz_check_error(checker, token, "%s has no values",
                     arm->kind == JZ_PATTERN_NULL       ? "`null`"
                     : arm->kind == JZ_PATTERN_WILDCARD ? "`_`"
                                                        : "The pattern");
    }
  } else if (member) {
    if (expected == 0 && values) {
      jz_check_error(checker, token, "`%s` has no values, remove the `()`",
                     member->name.text);
    } else if (count != expected) {
      jz_check_error(checker, token, "`%s` has %zu value%s, not %zu",
                     member->name.text, expected, expected == 1 ? "" : "s",
                     count);
    }
  }
}

static jz_stmt*
jz_check_expression_statement(jz_checker* checker, const jz_ast_node* node);

static void
jz_check_subject(jz_checker* checker,
                 const jz_ast_node* node,
                 const jz_type* type,
                 jz_handled* handled)
{
  handled->is_optional = type->kind == JZ_TYPE_OPTIONAL;
  const jz_type* inner = handled->is_optional ? type->element : type;
  if (inner->kind == JZ_TYPE_ENUM && !jz_type_is_known(inner)) {
    char text[JZ_TYPE_TEXT_MAX];
    jz_check_error(checker, jz_node_token(node),
                   "The type of %s is not known here, give it to a variable "
                   "with a type first",
                   jz_type_format(type, text, sizeof(text)));
    return;
  }

  switch (inner->kind) {
    case JZ_TYPE_ENUM:
      handled->count = inner->enum_info->member_count;
      break;
    case JZ_TYPE_BOOL:
      handled->count = 2;
      break;
    case JZ_TYPE_INT:
    case JZ_TYPE_FLOAT:
    case JZ_TYPE_STRING:
      break;
    case JZ_TYPE_ERROR:
      return;
    default: {
      char text[JZ_TYPE_TEXT_MAX];
      jz_check_error(checker, jz_node_token(node),
                     "`match` needs an enum, a number, a string or a bool, not "
                     "%s",
                     jz_type_format(type, text, sizeof(text)));
      return;
    }
  }

  handled->type = inner;
  handled->has = jz_check_new(checker, bool, handled->count);
}

/* A block instead of a value has to leave the statement around the match */
static void
jz_check_leaving_block(jz_checker* checker,
                       const jz_ast_node* node,
                       bool can_leave,
                       jz_match_arm* arm)
{
  const jz_token* token = jz_node_token(node);
  arm->body = jz_check_block(checker, node);
  if (!can_leave) {
    jz_check_error(checker, token,
                   "This arm needs a value. It can only have a block if the "
                   "`match` is all that a `let`, `=` or `return` gets");
  } else if (!checker->state.is_dead) {
    jz_check_error(checker, token,
                   "This arm needs a value, or has to end with `return`, "
                   "`break` or `continue`");
  }
  checker->state.is_dead = true;
}

/* In a statement, the arms have no values */
static jz_match*
jz_check_match(jz_checker* checker,
               const jz_ast_node* node,
               bool is_statement,
               bool can_leave)
{
  const jz_ast_node* subject_node = jz_node_condition(node);
  jz_match* match = jz_check_new(checker, jz_match, 1);
  match->subject = jz_check_expr(checker, subject_node);

  jz_handled handled = {0};
  jz_check_subject(checker, subject_node, match->subject->type, &handled);
  match->arms = jz_check_new(checker, jz_match_arm,
                             jz_node_count(node, JZ_RULE_ARM));

  const jz_state state = checker->state;
  jz_state after = {.is_dead = true};
  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (!jz_node_is(child, JZ_RULE_ARM)) {
      continue;
    }

    const jz_ast_node* pattern = jz_node_child(child, JZ_RULE_PATTERN);
    const jz_ast_node* body = child->children.last;
    jz_match_arm* arm = &match->arms[match->arm_count++];
    arm->line = (uint32_t)jz_node_token(pattern)->line;

    jz_scope scope = {.parent = checker->scope};
    checker->scope = &scope;
    const jz_enum_member* member =
      jz_check_pattern(checker, pattern, match, &handled, arm);
    jz_check_pattern_values(checker, pattern, handled.type, member, arm);
    checker->state = state;
    if (arm->kind == JZ_PATTERN_MEMBER || arm->kind == JZ_PATTERN_VALUE
        || (arm->kind == JZ_PATTERN_WILDCARD && handled.has_null)) {
      jz_check_remember(checker, &checker->state, match->subject);
    }

    bool is_block = jz_node_is(body, JZ_RULE_BLOCK);
    if (is_statement) {
      arm->body = is_block ? jz_check_block(checker, body)
                           : jz_check_expression_statement(checker, body);
    } else if (is_block) {
      jz_check_leaving_block(checker, body, can_leave, arm);
    } else {
      arm->value = can_leave ? jz_check_value(checker, body)
                             : jz_check_expr(checker, body);
    }
    checker->scope = scope.parent;
    after = jz_check_join(checker, after, checker->state);
  }

  bool misses_null =
    handled.is_optional && !handled.has_null && !handled.has_wildcard;
  checker->state = match->arm_count > 0 && !misses_null ? after : state;
  jz_check_all_handled(checker, jz_node_token(node), &handled);
  match->next = checker->matches;
  checker->matches = match;
  return match;
}

static jz_expr*
jz_check_match_expr(jz_checker* checker,
                    const jz_ast_node* node,
                    bool can_leave)
{
  const jz_token* token = jz_node_token(node);
  size_t error_count = checker->error_count;
  jz_match* match = jz_check_match(checker, node, false, can_leave);
  const jz_type* type = NULL;
  size_t i = 0;

  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (!jz_node_is(child, JZ_RULE_ARM)) {
      continue;
    }

    const jz_token* value_token = jz_node_token(child->children.last);
    const jz_expr* value = match->arms[i++].value;
    if (!value) {
      continue;
    }
    if (!jz_check_has_value(checker, value_token, value)) {
      type = &jz_type_error;
      continue;
    }

    const jz_type* joined;
    bool ok = !type
           || jz_type_join(checker->types_table, type, value->type, &joined);
    jz_check_require(checker, ok ? token : NULL);
    if (type && !joined) {
      char first[JZ_TYPE_TEXT_MAX];
      char second[JZ_TYPE_TEXT_MAX];
      jz_check_error(checker, value_token,
                     "Arms must have the same type, not %s and %s",
                     jz_type_format(type, first, sizeof(first)),
                     jz_type_format(value->type, second, sizeof(second)));
      joined = &jz_type_error;
    }
    type = type ? joined : value->type;
  }

  if (!type || type->kind == JZ_TYPE_ERROR) {
    if (checker->error_count == error_count) {
      jz_check_error(checker, token, "`match` needs an arm with a value");
    }
    return jz_expr_error(checker, token);
  }

  jz_expr* expr = jz_expr_new(checker, JZ_EXPR_MATCH, token, type);
  expr->match = match;
  return expr;
}

/* Only a call can do something without its result */
static jz_stmt*
jz_check_expression_statement(jz_checker* checker, const jz_ast_node* node)
{
  const jz_ast_node* inner = jz_node_ungroup(node);
  const jz_token* token = jz_node_token(inner);
  if (jz_node_is(inner, JZ_RULE_MATCH)) {
    jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_MATCH, token);
    stmt->match = jz_check_match(checker, inner, true, true);
    return stmt;
  }

  size_t error_count = checker->error_count;
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_EXPRESSION, token);
  stmt->value = jz_check_expr(checker, inner);
  if (inner->kind == JZ_AST_NODE_CALL
      || checker->error_count != error_count) {
    return stmt;
  }

  if (inner->kind != JZ_AST_NODE_BINARY && inner->kind != JZ_AST_NODE_UNARY) {
    jz_check_error(checker, token, "This value isn't used");
  } else {
    jz_check_error(checker, token, "The result of `%s` isn't used%s",
                   jz_token_punct_spelling(token->punct),
                   token->punct == JZ_TOKEN_PUNCT_EQUAL_EQUAL
                     ? ", assign with `=`"
                     : "");
  }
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
    case JZ_RULE_MATCH:
      return jz_check_expression_statement(checker, node);
    case JZ_RULE_WHILE:
      return jz_check_while(checker, node);
    case JZ_RULE_FOR:
      return jz_check_for(checker, node);
    case JZ_RULE_BREAK:
    case JZ_RULE_CONTINUE:
      if (checker->loop_depth == 0) {
        jz_check_error(checker, token, "`%s` needs a loop around it",
                       jz_token_keyword_spelling(token->keyword));
      } else if (node->rule == JZ_RULE_BREAK) {
        *checker->loop_exit =
          jz_check_join(checker, *checker->loop_exit, checker->state);
      }
      checker->state.is_dead = true;
      return jz_stmt_new(checker,
                         node->rule == JZ_RULE_BREAK ? JZ_STMT_BREAK
                                                     : JZ_STMT_CONTINUE,
                         token);
    default:
      return jz_check_expression_statement(checker, jz_node_expression(node));
  }
}

static jz_stmt*
jz_check_statements(jz_checker* checker, const jz_ast_node* node)
{
  jz_stmt* first = NULL;
  jz_stmt** last = &first;

  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (jz_node_is(child, JZ_RULE_STATEMENT)) {
      *last = jz_check_statement(checker, jz_node_first(child));
      last = &(*last)->next;
    }
  }

  return first;
}

static bool
jz_has_break(const jz_stmt* stmt);

static bool
jz_arms_have_break(const jz_match* match)
{
  for (size_t i = 0; i < match->arm_count; ++i) {
    const jz_match_arm* arm = &match->arms[i];
    if (jz_has_break(arm->body)
        || (arm->value && arm->value->kind == JZ_EXPR_MATCH
            && jz_arms_have_break(arm->value->match))) {
      return true;
    }
  }

  return false;
}

static bool
jz_has_break(const jz_stmt* stmt)
{
  for (; stmt; stmt = stmt->next) {
    if (stmt->kind == JZ_STMT_BREAK) {
      return true;
    }
    if (stmt->value && stmt->value->kind == JZ_EXPR_MATCH
        && jz_arms_have_break(stmt->value->match)) {
      return true;
    }
    if (stmt->kind == JZ_STMT_IF
        && (jz_has_break(stmt->body) || jz_has_break(stmt->otherwise))) {
      return true;
    }
    if (stmt->kind == JZ_STMT_MATCH && jz_arms_have_break(stmt->match)) {
      return true;
    }
  }

  return false;
}

static bool
jz_every_arm_returns(const jz_match* match)
{
  for (size_t i = 0; i < match->arm_count; ++i) {
    if (!jz_always_returns(match->arms[i].body)) {
      return false;
    }
  }

  return match->arm_count > 0;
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
      case JZ_STMT_MATCH:
        if (jz_every_arm_returns(stmt->match)) {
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
  if (jz_is_builtin_type(name)
      || jz_is_declared(checker, JZ_SPACE_TYPES, name)) {
    jz_check_error(checker, name, "The type `%.*s` is already declared",
                   jz_ident_args(name));
  }
}

static void
jz_check_declare_struct(jz_checker* checker,
                        const jz_ast_node* node,
                        jz_struct_kind kind)
{
  const jz_token* name = jz_node_ident(node);
  jz_check_type_name(checker, name);

  jz_struct_info* info = jz_check_new_static(checker, jz_struct_info, 1);
  info->name = jz_check_full_name(checker, name);
  info->kind = kind;
  info->index = checker->program->struct_count++;

  jz_struct_decl* decl = jz_check_new(checker, jz_struct_decl, 1);
  decl->info = info;
  decl->module = checker->module;
  decl->node = node;
  decl->type =
    jz_check_require(checker, jz_type_struct(checker->types_table, info));
  *checker->last_struct = decl;
  checker->last_struct = &decl->next;
  jz_check_add_symbol(checker, JZ_SYMBOL_STRUCT, name)->structure = decl;
}

static void
jz_check_declare_enum(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* name = jz_node_ident(node);
  jz_check_type_name(checker, name);

  size_t count = jz_node_count(node, JZ_RULE_ENUM_MEMBER);
  jz_enum_info* info = jz_check_new_static(checker, jz_enum_info, 1);
  info->name = jz_check_full_name(checker, name);
  info->members = jz_check_new_static(checker, jz_enum_member, count);

  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (!jz_node_is(child, JZ_RULE_ENUM_MEMBER)) {
      continue;
    }

    const jz_token* member = jz_node_ident(child);
    for (size_t i = 0; i < info->member_count; ++i) {
      if (info->members[i].name.id == member->ident.id) {
        jz_check_error(checker, member, "`%s` is already declared",
                       info->members[i].name.text);
      }
    }
    info->members[info->member_count++] = (jz_enum_member){
      .info = info,
      .name = jz_check_name(checker, member),
    };
    info->has_values |= jz_node_child(child, JZ_RULE_ENUM_VALUES) != NULL;
  }

  jz_enum_decl* decl = jz_check_new(checker, jz_enum_decl, 1);
  decl->info = info;
  decl->index = checker->program->enum_count++;
  decl->module = checker->module;
  decl->node = node;
  decl->constructors = jz_check_new(checker, jz_hir_function*, count);
  *checker->last_enum = decl;
  checker->last_enum = &decl->next;
  jz_check_add_symbol(checker, JZ_SYMBOL_ENUM, name)->enumeration = decl;
}

static void
jz_check_declare_trait(jz_checker* checker, const jz_ast_node* node)
{
  const jz_token* name = jz_node_ident(node);
  jz_check_type_name(checker, name);

  jz_trait_decl* decl = jz_check_new(checker, jz_trait_decl, 1);
  decl->name = jz_check_full_name(checker, name).text;
  decl->module = checker->module;
  decl->node = node;
  jz_check_add_symbol(checker, JZ_SYMBOL_TRAIT, name)->trait = decl;
  if (checker->module->name.id == jz_id_of("math")
      && jz_ident_is(name, "Number")
      && jz_node_count(node, JZ_RULE_TRAIT_METHOD) == 0) {
    checker->number_bound = jz_check_new(checker, jz_bound, 1);
    checker->number_bound->trait = decl;
  }

  const jz_ast_node* method = node->children.first;
  for (; method; method = method->next) {
    if (!jz_node_is(method, JZ_RULE_TRAIT_METHOD)) {
      continue;
    }
    const jz_ast_node* signature = jz_node_child(method, JZ_RULE_SIGNATURE);
    if (jz_node_child(signature, JZ_RULE_TYPE_PARAMS)) {
      jz_check_error(checker, jz_node_ident(signature),
                     "The methods of a trait can't be generic");
    }
  }
}

static void
jz_check_list_function(jz_checker* checker,
                       jz_hir_function* function,
                       const char* name,
                       const jz_token* token)
{
  function->name = name;
  function->file = token->file;
  function->line = (uint32_t)token->line;
  function->column = (uint32_t)token->column;
  function->index = checker->function_count++;
  function->next = checker->functions;
  checker->functions = function;
}

static jz_hir_function*
jz_check_add_function(jz_checker* checker,
                      const char* name,
                      const jz_token* token)
{
  jz_hir_function* function = jz_check_new(checker, jz_hir_function, 1);
  jz_check_list_function(checker, function, name, token);
  return function;
}

static jz_pending_body*
jz_check_add_body(jz_checker* checker,
                  jz_hir_function* function,
                  const jz_ast_node* body,
                  const jz_type* self,
                  bool is_default)
{
  jz_pending_body* pending = jz_check_new(checker, jz_pending_body, 1);
  pending->function = function;
  pending->module = checker->module;
  pending->body = body;
  pending->self = self;
  pending->is_default = is_default;
  *checker->last_body = pending;
  checker->last_body = &pending->next;
  return pending;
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
  info->fields.items = jz_check_new_static(checker, jz_field, count);
  decl->defaults = jz_check_new(checker, jz_field_default, count);

  const jz_ast_node* node = decl->node->children.first;
  for (; node; node = node->next) {
    if (!jz_node_is(node, JZ_RULE_FIELD)) {
      continue;
    }

    const jz_token* name = jz_node_ident(node);
    size_t i;
    if (jz_find_field(info, name, &i)) {
      jz_check_error(checker, name, "The field `%.*s` is already declared",
                     jz_ident_args(name));
    }

    i = info->fields.count;
    const jz_ast_node* annotation =
      jz_node_child(node, JZ_RULE_TYPE_ANNOTATION);
    const jz_type* type =
      jz_check_type(checker, jz_node_child(annotation, JZ_RULE_TYPE));
    info->fields.items[i] = (jz_field){.name = jz_check_name(checker, name), .type = type};
    ++info->fields.count;

    const jz_ast_node* value = jz_node_child(node, JZ_RULE_FIELD_DEFAULT);
    if (!value) {
      continue;
    }

    value = jz_node_expression(value);
    decl->defaults[i].value = value;

    /* Literals are inlined, but one body still checks their type */
    jz_hir_function* function;
    if (jz_is_literal_default(value)) {
      function = jz_check_new(checker, jz_hir_function, 1);
    } else {
      const char* full_name =
        jz_check_join_name(checker, info->name.text,
                           info->fields.items[i].name.text);
      function = jz_check_add_function(checker, full_name, name);
      decl->defaults[i].function = function;
      decl->defaults[i].is_listed = true;
    }
    decl->defaults[i].body = function;
    function->type = jz_check_require(
      checker,
      jz_type_function(checker->types_table, (jz_type_list){0}, type));
    jz_check_add_body(checker, function, value, NULL, true);
  }
}

/*
 * Structs without anything to count are inline if they are small. It can't be
 * noticed from the outside, other than by the speed.
 */
static void
jz_check_layout(jz_checker* checker, jz_struct_decl* decl)
{
  jz_struct_info* info = decl->info;
  if (info->kind != JZ_STRUCT_COUNTED || info->width > 0) {
    return;
  }

  /* A struct that contains itself gets here again, and isn't plain then */
  info->width = 1;
  bool is_plain = true;
  bool is_inline = info->fields.count > 0;
  size_t width = 0;
  for (size_t i = 0; i < info->fields.count; ++i) {
    const jz_type* type = info->fields.items[i].type;
    if (type->kind == JZ_TYPE_STRUCT) {
      jz_check_layout(checker, jz_struct_of(checker, type));
      is_plain &= type->struct_info->is_plain;
    } else {
      is_plain &= !jz_type_is_counted(type);
    }
    is_inline &= !jz_type_is_counted(type);
    width += jz_type_width(type);
  }

  info->is_plain = is_plain;
  if (is_inline && width <= JZ_SPREAD_MAX) {
    info->can_spread = true;
    info->width = width;
  }
  if (is_inline && width <= JZ_INLINE_MAX) {
    info->kind = JZ_STRUCT_INLINE;
  }
}

/* Returns the types, and makes the parameters unless `out` is NULL */
static jz_type_list
jz_check_params(jz_checker* checker,
                const jz_ast_node* node,
                const jz_type* self,
                jz_variable** out)
{
  size_t count = jz_node_count(node, JZ_RULE_PARAM) + (self ? 1 : 0);
  jz_type_list types = jz_check_new_types(checker, count);
  jz_variable* params = NULL;
  if (out) {
    *out = params = jz_check_new(checker, jz_variable, count);
  }

  bool is_enum = node->rule == JZ_RULE_ENUM_VALUES;
  size_t i = 0;
  if (self) {
    types.items[i] = self;
    if (params) {
      params[i] = (jz_variable){
        .name = jz_check_new_name(checker, jz_node_token(node), "self"),
        .type = self,
      };
    }
    ++i;
  }

  const jz_ast_node* param = node->children.first;
  for (; param; param = param->next) {
    if (!jz_node_is(param, JZ_RULE_PARAM)) {
      continue;
    }

    const jz_ast_node* annotation =
      jz_node_child(param, JZ_RULE_TYPE_ANNOTATION);
    types.items[i] =
      jz_check_type(checker, jz_node_child(annotation, JZ_RULE_TYPE));
    if (params) {
      const jz_token* name = jz_node_ident(param);
      if (!is_enum) {
        jz_check_not_builtin(checker, name);
      }
      for (size_t j = 0; j < i; ++j) {
        if (params[j].name.id == name->ident.id) {
          jz_check_error(checker, name,
                         "The parameter `%s` is already declared",
                         params[j].name.text);
        }
      }
      params[i] = (jz_variable){
        .name = jz_check_name(checker, name),
        .type = types.items[i],
      };
    }
    ++i;
  }

  return types;
}

static jz_generic*
jz_check_type_params(jz_checker* checker, const jz_ast_node* signature);

/* All types are declared by now, so that no parameter takes their names */
static void
jz_check_enum_params(jz_checker* checker, jz_enum_decl* decl)
{
  jz_enum_info* info = decl->info;
  decl->generic = jz_check_type_params(checker, decl->node);
  if (decl->generic) {
    jz_type_list params = decl->generic->params;
    info->params.items = jz_check_new_static(checker, const jz_type*,
                                             params.count);
    info->params.count = params.count;
    for (size_t i = 0; i < params.count; ++i) {
      info->params.items[i] = params.items[i];
    }
    decl->generic->pattern = jz_check_new(checker, jz_hir_function, 1);
    decl->generic->pattern->name = info->name.text;
  }

  decl->type = jz_check_require(
    checker, jz_type_enum(checker->types_table, info, info->params));
}

/* Marks the parameters in a function type. Returns whether any is new */
static bool
jz_check_exact_params(const jz_type* type, bool is_exact)
{
  bool found = false;
  switch (type->kind) {
    case JZ_TYPE_PARAM:
      if (is_exact && type->param_use != JZ_PARAM_EXACT) {
        ((jz_type*)type)->param_use = JZ_PARAM_EXACT;
        found = true;
      }
      return found;
    case JZ_TYPE_ARRAY:
    case JZ_TYPE_OPTIONAL:
      return jz_check_exact_params(type->element, is_exact);
    case JZ_TYPE_DICT:
      return jz_check_exact_params(type->dict.value, is_exact);
    case JZ_TYPE_ENUM:
      for (size_t i = 0; i < type->enum_args.count; ++i) {
        const jz_type* param = type->enum_info->params.items[i];
        found |= jz_check_exact_params(
          type->enum_args.items[i],
          is_exact || param->param_use == JZ_PARAM_EXACT);
      }
      return found;
    case JZ_TYPE_FUNCTION:
      for (size_t i = 0; i < type->function.params.count; ++i) {
        found |= jz_check_exact_params(type->function.params.items[i], true);
      }
      return jz_check_exact_params(type->function.result, true) || found;
    default:
      return false;
  }
}

/* Enums can contain each other, so this goes on until nothing changes */
static void
jz_check_enum_param_uses(jz_checker* checker)
{
  bool found = true;
  while (found) {
    found = false;
    const jz_enum_decl* decl = checker->enums;
    for (; decl; decl = decl->next) {
      for (size_t i = 0; decl->generic && i < decl->info->member_count; ++i) {
        const jz_field_list values = decl->info->members[i].values;
        for (size_t j = 0; j < values.count; ++j) {
          found |= jz_check_exact_params(values.items[j].type, false);
        }
      }
    }
  }
}

/* Members with values are called like functions, so they look like one */
static void
jz_check_enum_values(jz_checker* checker, jz_enum_decl* decl)
{
  checker->generic = decl->generic;
  checker->types = decl->info->params;
  checker->is_pattern = decl->generic != NULL;

  size_t i = 0;
  const jz_ast_node* node = decl->node->children.first;
  for (; node; node = node->next) {
    if (!jz_node_is(node, JZ_RULE_ENUM_MEMBER)) {
      continue;
    }

    size_t index = i++;
    jz_enum_member* member = &decl->info->members[index];
    const jz_ast_node* values = jz_node_child(node, JZ_RULE_ENUM_VALUES);
    if (!values) {
      continue;
    }

    if (jz_node_count(values, JZ_RULE_PARAM) == 0) {
      jz_check_error(checker, jz_node_ident(node),
                     "`%s` has no values, remove the `()`",
                     member->name.text);
      continue;
    }

    jz_hir_function* constructor = jz_check_new(checker, jz_hir_function, 1);
    constructor->name =
      jz_check_join_name(checker, decl->info->name.text, member->name.text);
    jz_type_list types =
      jz_check_params(checker, values, NULL, &constructor->params);
    constructor->type = jz_check_require(
      checker,
      jz_type_function(checker->types_table, types, decl->type));
    decl->constructors[index] = constructor;

    member->values = (jz_field_list){
      .items = jz_check_new_static(checker, jz_field, types.count),
      .count = types.count,
    };
    for (size_t j = 0; j < types.count; ++j) {
      member->values.items[j] =
        (jz_field){.name = constructor->params[j].name,
                   .type = types.items[j]};
    }
  }

  checker->generic = NULL;
  checker->is_pattern = false;
}

static const jz_type*
jz_check_signature(jz_checker* checker,
                   const jz_ast_node* node,
                   const jz_type* self,
                   jz_variable** params)
{
  jz_type_list types = jz_check_params(checker, node, self, params);
  const jz_type* result = jz_check_return_type(checker, node);
  return jz_check_require(
    checker, jz_type_function(checker->types_table, types, result));
}

static const jz_type*
jz_check_new_param(jz_checker* checker, jz_name name, size_t index)
{
  jz_type* type = jz_check_new_static(checker, jz_type, 1);
  type->kind = JZ_TYPE_PARAM;
  type->param = name;
  type->param_index = index;
  return type;
}

/* The methods of a trait for a type parameter */
static jz_method*
jz_check_bound_methods(jz_checker* checker,
                       const jz_trait_decl* trait,
                       const jz_type* param)
{
  const jz_type* self = checker->self;
  const jz_module* module = checker->module;
  checker->self = param;
  checker->module = trait->module;

  jz_method* methods = NULL;
  const jz_ast_node* child = trait->node->children.first;
  for (; child; child = child->next) {
    if (!jz_node_is(child, JZ_RULE_TRAIT_METHOD)) {
      continue;
    }

    const jz_ast_node* signature = jz_node_child(child, JZ_RULE_SIGNATURE);
    jz_method* method = jz_check_new(checker, jz_method, 1);
    method->name = jz_check_name(checker, jz_node_ident(signature));
    method->next = methods;
    methods = method;

    jz_hir_function* function = jz_check_new(checker, jz_hir_function, 1);
    function->name =
      jz_check_join_name(checker, trait->name, method->name.text);
    function->type =
      jz_check_signature(checker, signature, param, &function->params);
    method->function = function;
  }

  checker->self = self;
  checker->module = module;
  return methods;
}

/* Returns NULL after an error */
static const jz_trait_decl*
jz_check_trait(jz_checker* checker, const jz_ast_node* node)
{
  jz_path path;
  if (!jz_check_path(checker, node, &path)) {
    return NULL;
  }

  const jz_trait_decl* trait = jz_find_trait(checker, path);
  if (!trait) {
    jz_check_unknown(checker, "trait", path);
  }

  return trait;
}

/* The traits in `<T: A + B>` */
static jz_bound*
jz_check_type_bounds(jz_checker* checker,
                     const jz_ast_node* node,
                     const jz_type* param)
{
  node = jz_node_child(node, JZ_RULE_TYPE_BOUNDS);
  if (!node) {
    return NULL;
  }

  size_t count = 0;
  jz_bound* bounds = NULL;
  jz_bound** last = &bounds;
  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (!jz_node_is(child, JZ_RULE_PATH)) {
      continue;
    }

    ++count;
    const jz_trait_decl* trait = jz_check_trait(checker, child);
    if (!trait) {
      continue;
    }

    *last = jz_check_new(checker, jz_bound, 1);
    (*last)->trait = trait;
    (*last)->methods = jz_check_bound_methods(checker, trait, param);
    last = &(*last)->next;
  }

  if (count == 0) {
    jz_check_error(checker, jz_node_token(node), "`%s` needs a trait after `:`",
                   param->param.text);
  }

  return bounds;
}

/* For a signature or an enum. Returns NULL without `<T>` */
static jz_generic*
jz_check_type_params(jz_checker* checker, const jz_ast_node* signature)
{
  const jz_ast_node* node = jz_node_child(signature, JZ_RULE_TYPE_PARAMS);
  if (!node) {
    return NULL;
  }

  size_t count = jz_node_count(node, JZ_RULE_TYPE_PARAM);
  jz_generic* generic = jz_check_new(checker, jz_generic, 1);
  generic->params.items = jz_check_new(checker, const jz_type*, count);
  generic->bounds = jz_check_new(checker, jz_bound*, count);
  if (count == 0) {
    jz_check_error(checker, jz_node_ident(signature),
                   "`%.*s` has no type parameters, remove the `<>`",
                   jz_ident_args(jz_node_ident(signature)));
  }

  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (!jz_node_is(child, JZ_RULE_TYPE_PARAM)) {
      continue;
    }

    const jz_token* name = jz_node_ident(child);
    jz_check_type_name(checker, name);
    for (size_t i = 0; i < generic->params.count; ++i) {
      if (generic->params.items[i]->param.id == name->ident.id) {
        jz_check_error(checker, name, "The type `%s` is already declared",
                       generic->params.items[i]->param.text);
      }
    }
    const jz_type* param =
      jz_check_new_param(checker, jz_check_name(checker, name),
                         generic->params.count);
    if (signature->rule != JZ_RULE_ENUM) {
      generic->bounds[generic->params.count] =
        jz_check_type_bounds(checker, child, param);
    } else if (jz_node_child(child, JZ_RULE_TYPE_BOUNDS)) {
      jz_check_error(checker, name, "The types of an enum can't need a trait");
    }
    generic->params.items[generic->params.count++] = param;
  }

  return generic;
}

static jz_hir_function*
jz_check_add_generic(jz_checker* checker,
                     jz_generic* generic,
                     const char* name,
                     const jz_token* token)
{
  generic->pattern = jz_check_new(checker, jz_hir_function, 1);
  generic->pattern->name = name;
  generic->pattern->generic = generic;
  generic->token = token;
  generic->module = checker->module;
  *checker->last_generic = generic;
  checker->last_generic = &generic->next;
  return generic->pattern;
}

static jz_hir_function*
jz_check_declare_function(jz_checker* checker,
                          const jz_ast_node* node,
                          const char* name,
                          const jz_type* self)
{
  const jz_ast_node* signature = jz_node_child(node, JZ_RULE_SIGNATURE);
  bool external = node->rule == JZ_RULE_EXTERNAL_FUNCTION;
  const jz_token* token = jz_node_ident(signature);
  size_t error_count = checker->error_count;
  jz_generic* generic = jz_check_type_params(checker, signature);
  checker->generic = generic;
  checker->types = generic ? generic->params : (jz_type_list){0};
  jz_variable* params;
  const jz_type* type = jz_check_signature(checker, signature, self, &params);
  checker->generic = NULL;

  jz_hir_function* function =
    generic ? jz_check_add_generic(checker, generic, name, token)
            : jz_check_add_function(checker, name, token);
  function->type = type;
  function->params = params;
  function->external = external;
  function->can_find = !external;
  function->host_name = name;
  if (generic) {
    generic->self = self;
    generic->body = external ? NULL : jz_node_child(node, JZ_RULE_BLOCK);
    generic->has_errors = checker->error_count != error_count;
  } else if (!external) {
    jz_check_add_body(checker, function, jz_node_child(node, JZ_RULE_BLOCK),
                      self, false);
  }

  return function;
}

static const jz_ast_node*
jz_find_signature(const jz_ast_node* parent,
                  jz_rule_name rule,
                  jz_id name)
{
  const jz_ast_node* node = parent->children.first;
  for (; node; node = node->next) {
    if (jz_node_is(node, rule)) {
      const jz_ast_node* signature = jz_node_child(node, JZ_RULE_SIGNATURE);
      if (jz_node_ident(signature)->ident.id == name) {
        return signature;
      }
    }
  }

  return NULL;
}

static void
jz_check_trait_impl(jz_checker* checker,
                    jz_struct_decl* decl,
                    const jz_ast_node* impl,
                    const jz_ast_node* path)
{
  const jz_token* name = jz_node_ident(path);
  const jz_trait_decl* trait = jz_check_trait(checker, path);
  if (!trait) {
    return;
  }
  if (checker->number_bound && checker->number_bound->trait == trait) {
    jz_check_error(checker, name, "Only int and float can have the trait `%s`",
                   trait->name);
    return;
  }

  jz_bound* bound = jz_check_new(checker, jz_bound, 1);
  *bound = (jz_bound){.trait = trait, .next = decl->traits};
  decl->traits = bound;

  const jz_ast_node* node = trait->node->children.first;
  for (; node; node = node->next) {
    if (!jz_node_is(node, JZ_RULE_TRAIT_METHOD)) {
      continue;
    }

    const jz_ast_node* signature = jz_node_child(node, JZ_RULE_SIGNATURE);
    const jz_token* wanted = jz_node_ident(signature);
    const jz_method* method = jz_find_method(decl, wanted);
    if (!method || method->impl != impl) {
      jz_check_error(checker, name, "`%s` doesn't implement `%.*s` of `%s`",
                     decl->info->name.text, jz_ident_args(wanted),
                     trait->name);
      continue;
    }

    const jz_module* module = checker->module;
    checker->module = trait->module;
    const jz_type* type =
      jz_check_signature(checker, signature, decl->type, NULL);
    checker->module = module;
    if (type != method->function->type || method->function->generic) {
      jz_check_error(checker, name,
                     "The signature of `%s` doesn't match the trait `%s`",
                     method->function->name, trait->name);
    }
  }

  const jz_method* method = decl->methods;
  for (; method; method = method->next) {
    if (method->impl == impl
        && !jz_find_signature(trait->node, JZ_RULE_TRAIT_METHOD,
                              method->name.id)) {
      jz_check_error(checker, name, "The trait `%s` has no method `%s`",
                     trait->name, method->name.text);
    }
  }
}

static void
jz_check_impl(jz_checker* checker, const jz_ast_node* node)
{
  const jz_ast_node* target = jz_node_child(node, JZ_RULE_PATH);
  const jz_ast_node* trait = NULL;
  jz_path path;
  if (!jz_check_path(checker, target, &path)) {
    return;
  }

  jz_struct_decl* decl = jz_find_struct(checker, path);
  if (!decl) {
    jz_check_unknown(checker, "struct", path);
    return;
  }

  checker->self = decl->type;

  const jz_ast_node* child = node->children.first;
  for (; child; child = child->next) {
    if (jz_node_is(child, JZ_RULE_PATH)) {
      trait = child != target ? child : trait;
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
                     decl->info->name.text, jz_ident_args(method_name));
    }

    jz_method* method = jz_check_new(checker, jz_method, 1);
    method->name = jz_check_name(checker, method_name);
    method->impl = node;
    const char* full_name =
      jz_check_join_name(checker, decl->info->name.text, method->name.text);
    method->function =
      jz_check_declare_function(checker, child, full_name, decl->type);
    method->next = decl->methods;
    decl->methods = method;
  }

  if (trait) {
    jz_check_trait_impl(checker, decl, node, trait);
  }

  checker->self = NULL;
}

#define JZ_BUILTIN_PARAMS 3

/*
 * A function of jz_library.c. The host can replace the ones without a dot in
 * their name, and can't use the names of the others by accident.
 */
typedef struct
{
  const char* host_name;
  size_t type_count; /* 1 for T, 2 for T and U */
  struct
  {
    const char* name;
    const jz_type* type;
  } params[JZ_BUILTIN_PARAMS];
  const jz_type* result;
} jz_builtin;

static jz_hir_function*
jz_check_declare_builtin(jz_checker* checker,
                         const jz_token* token,
                         const jz_builtin* builtin,
                         const jz_type** type_params)
{
  const char* name = builtin->host_name + (builtin->host_name[0] == '.');
  jz_hir_function* function;
  if (builtin->type_count > 0) {
    jz_generic* generic = jz_check_new(checker, jz_generic, 1);
    generic->params = (jz_type_list){type_params, builtin->type_count};
    generic->bounds = jz_check_new(checker, jz_bound*, builtin->type_count);
    function = jz_check_add_generic(checker, generic, name, token);
  } else {
    function = jz_check_add_function(checker, name, token);
  }

  const jz_type* types[JZ_BUILTIN_PARAMS];
  size_t count = 0;
  function->params = jz_check_new(checker, jz_variable, JZ_BUILTIN_PARAMS);
  while (count < JZ_BUILTIN_PARAMS && builtin->params[count].name) {
    types[count] = builtin->params[count].type;
    function->params[count] = (jz_variable){
      .name = jz_check_new_name(checker, token, builtin->params[count].name),
      .type = types[count],
    };
    ++count;
  }

  function->host_name = builtin->host_name;
  function->external = true;
  function->type = jz_check_require(
    checker,
    jz_type_function(checker->types_table, (jz_type_list){types, count},
                     builtin->result));
  return function;
}

static const jz_type*
jz_check_callback_type(jz_checker* checker,
                       const jz_type* a,
                       const jz_type* b,
                       const jz_type* result)
{
  const jz_type* items[] = {a, b};
  jz_type_list params = {items, b ? 2 : 1};
  return jz_check_require(
    checker, jz_type_function(checker->types_table, params, result));
}

static jz_symbol*
jz_check_new_builtins(jz_checker* checker,
                      const jz_token* token,
                      const jz_builtin* builtins,
                      size_t count,
                      const jz_type** type_params)
{
  jz_symbol* symbols = jz_check_new(checker, jz_symbol, count);
  for (size_t i = 0; i < count; ++i) {
    jz_hir_function* function =
      jz_check_declare_builtin(checker, token, &builtins[i], type_params);
    symbols[i].kind = JZ_SYMBOL_FUNCTION;
    symbols[i].function = function;
    symbols[i].name = jz_check_new_name(checker, token, function->name).id;
    symbols[i].next = i + 1 < count ? &symbols[i + 1] : NULL;
  }

  return symbols;
}

static void
jz_check_declare_builtins(jz_checker* checker, const jz_token* token)
{
  jz_type_table* table = checker->types_table;
  const jz_type** params = jz_check_new(checker, const jz_type*, 2);
  const jz_type* t = params[0] =
    jz_check_new_param(checker, jz_check_new_name(checker, token, "T"), 0);
  const jz_type* u = params[1] =
    jz_check_new_param(checker, jz_check_new_name(checker, token, "U"), 1);
  const jz_type** entry = jz_check_new(checker, const jz_type*, 2);
  const jz_type* k = entry[0] =
    jz_check_new_param(checker, jz_check_new_name(checker, token, "K"), 0);
  const jz_type* v = entry[1] =
    jz_check_new_param(checker, jz_check_new_name(checker, token, "V"), 1);
  ((jz_type*)k)->param_use = JZ_PARAM_KEY;
  const jz_type* dict = jz_check_require(checker, jz_type_dict(table, k, v));
  const jz_type* keys = jz_check_require(checker, jz_type_array(table, k));
  const jz_type* items = jz_check_require(checker, jz_type_array(table, t));
  const jz_type* mapped = jz_check_require(checker, jz_type_array(table, u));
  const jz_type* ints =
    jz_check_require(checker, jz_type_array(table, &jz_type_int));
  const jz_type* found = jz_check_require(checker, jz_type_optional(table, t));
  const jz_type* line =
    jz_check_require(checker, jz_type_optional(table, &jz_type_string));
  const jz_type* texts =
    jz_check_require(checker, jz_type_array(table, &jz_type_string));
  const jz_type* maybe_int =
    jz_check_require(checker, jz_type_optional(table, &jz_type_int));
  const jz_type* maybe_float =
    jz_check_require(checker, jz_type_optional(table, &jz_type_float));
  const jz_type* test =
    jz_check_callback_type(checker, t, NULL, &jz_type_bool);
  const jz_type* order = jz_check_callback_type(checker, t, t, &jz_type_bool);

  const jz_builtin functions[] = {
    {"print", 1, {{"value", t}}, &jz_type_void},
    {"input", 0, {{NULL, NULL}}, line},
    {"prompt", 0, {{"text", &jz_type_string}}, line},
    {".range", 0, {{"start", &jz_type_int}, {"end", &jz_type_int}}, ints},
  };
  checker->builtins = jz_check_new_builtins(checker, token, functions,
                                            jz_countof(functions), params);

  const jz_builtin any[] = {
    {".toString", 1, {{"self", t}}, &jz_type_string},
  };
  checker->any_methods =
    jz_check_new_builtins(checker, token, any, jz_countof(any), params);

  const jz_builtin string[] = {
    {".length", 0, {{"self", &jz_type_string}}, &jz_type_int},
    {".format",
     0,
     {{"self", &jz_type_string}, {"values", items}},
     &jz_type_string},
    {".contains",
     0,
     {{"self", &jz_type_string}, {"wanted", &jz_type_string}},
     &jz_type_bool},
    {".slice",
     0,
     {{"self", &jz_type_string}, {"start", &jz_type_int}, {"end", &jz_type_int}},
     &jz_type_string},
    {".split",
     0,
     {{"self", &jz_type_string}, {"separator", &jz_type_string}},
     texts},
    {".toInt", 0, {{"self", &jz_type_string}}, maybe_int},
    {".toFloat", 0, {{"self", &jz_type_string}}, maybe_float},
  };
  checker->string_methods =
    jz_check_new_builtins(checker, token, string, jz_countof(string), params);

  const jz_builtin array[] = {
    {".length", 1, {{"self", items}}, &jz_type_int},
    {".contains", 1, {{"self", items}, {"wanted", t}}, &jz_type_bool},
    {".reverse", 1, {{"self", items}}, items},
    {".find", 1, {{"self", items}, {"matches", test}}, found},
    {".any", 1, {{"self", items}, {"matches", test}}, &jz_type_bool},
    {".all", 1, {{"self", items}, {"matches", test}}, &jz_type_bool},
    {".filter", 1, {{"self", items}, {"keep", test}}, items},
    {".map",
     2,
     {{"self", items}, {"f", jz_check_callback_type(checker, t, NULL, u)}},
     mapped},
    {".reduce",
     2,
     {{"self", items},
      {"start", u},
      {"f", jz_check_callback_type(checker, u, t, u)}},
     u},
    {".slice",
     1,
     {{"self", items}, {"start", &jz_type_int}, {"end", &jz_type_int}},
     items},
    {".with",
     1,
     {{"self", items}, {"index", &jz_type_int}, {"value", t}},
     items},
    {".sort", 1, {{"self", items}}, items},
    {".sortBy", 1, {{"self", items}, {"isBefore", order}}, items},
    {".join",
     0,
     {{"self", texts}, {"separator", &jz_type_string}},
     &jz_type_string},
  };
  checker->array_methods =
    jz_check_new_builtins(checker, token, array, jz_countof(array), params);

  const jz_builtin dictionary[] = {
    {".length", 2, {{"self", dict}}, &jz_type_int},
    {".keys", 2, {{"self", dict}}, keys},
    {".without", 2, {{"self", dict}, {"key", k}}, dict},
  };
  checker->dict_methods = jz_check_new_builtins(
    checker, token, dictionary, jz_countof(dictionary), entry);
}

static void
jz_check_body(jz_checker* checker, const jz_pending_body* pending)
{
  if (pending->generic && pending->generic->has_errors) {
    return;
  }

  jz_hir_function* function = pending->function;
  const jz_type* result = function->type->function.result;
  checker->module = pending->module;
  checker->state = (jz_state){0};
  jz_scope scope = {0};
  checker->scope = &scope;
  checker->self = pending->self;
  checker->result = result;
  checker->matches = NULL;
  checker->generic = pending->generic;
  checker->types = pending->types;

  if (pending->is_default) {
    const jz_token* token = jz_node_token(pending->body);
    jz_expr* value = jz_check_expr(checker, pending->body);
    jz_check_assignable(checker, token, value->type, result, "The default");
    function->body = jz_stmt_new_return(checker, token, value);
  } else {
    for (size_t i = 0; i < function->type->function.params.count; ++i) {
      jz_check_bind(checker, &scope, &function->params[i]);
    }

    function->body = jz_check_statements(checker, pending->body);
    if (result->kind != JZ_TYPE_VOID && !jz_always_returns(function->body)) {
      jz_check_error(checker, pending->body->children.last->token,
                     "`%s` must return a value on every path", function->name);
    }
  }

  function->matches = checker->matches;
  checker->scope = NULL;
  checker->self = NULL;
  checker->result = NULL;
  checker->generic = NULL;
}

/* The result only shows whether there are errors, so nothing of it is kept */
static void
jz_check_pattern_body(jz_checker* checker, jz_generic* generic)
{
  jz_hir_function* functions = checker->functions;
  size_t function_count = checker->function_count;
  size_t error_count = checker->error_count;
  const jz_pending_body pending = {
    .function = generic->pattern,
    .module = generic->module,
    .body = generic->body,
    .self = generic->self,
    .generic = generic,
    .types = generic->params,
  };
  checker->is_pattern = true;
  jz_check_body(checker, &pending);
  checker->is_pattern = false;
  checker->functions = functions;
  checker->function_count = function_count;
  generic->has_errors |= checker->error_count != error_count;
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
jz_check_declare_types(jz_checker* checker, const jz_module* module)
{
  checker->module = module;

  const jz_ast_node* child = module->root->children.first;
  for (; child; child = child->next) {
    if (!jz_node_is(child, JZ_RULE_DECLARATION)) {
      continue;
    }

    const jz_ast_node* node = jz_check_open_declaration(checker, child);
    switch (node->rule) {
      case JZ_RULE_STRUCT:
        jz_check_declare_struct(checker, node, JZ_STRUCT_COUNTED);
        break;
      case JZ_RULE_EXTERNAL_STRUCT:
        jz_check_declare_struct(checker, node, JZ_STRUCT_EXTERNAL);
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
  checker->is_exported = false;
}

static void
jz_check_declare_functions(jz_checker* checker, const jz_module* module)
{
  checker->module = module;

  const jz_ast_node* child = module->root->children.first;
  for (; child; child = child->next) {
    if (!jz_node_is(child, JZ_RULE_DECLARATION)) {
      continue;
    }

    const jz_ast_node* node = jz_check_open_declaration(checker, child);
    if (node->rule == JZ_RULE_IMPL) {
      jz_check_impl(checker, node);
    } else if (node->rule == JZ_RULE_FUNCTION
               || node->rule == JZ_RULE_EXTERNAL_FUNCTION) {
      const jz_token* name =
        jz_node_ident(jz_node_child(node, JZ_RULE_SIGNATURE));
      jz_check_not_builtin(checker, name);
      if (jz_is_declared(checker, JZ_SPACE_VALUES, name)) {
        jz_check_error(checker, name, "The function `%.*s` is already declared",
                       jz_ident_args(name));
      }
      jz_hir_function* function = jz_check_declare_function(
        checker, node, jz_check_full_name(checker, name).text, NULL);
      jz_check_add_symbol(checker, JZ_SYMBOL_FUNCTION, name)->function =
        function;
    }
  }
  checker->is_exported = false;
}

/* The statements outside of functions become a function of their own */
static jz_hir_function*
jz_check_module(jz_checker* checker, const jz_module* module)
{
  checker->module = module;

  const char* name = "<main>";
  if (module->name.id) {
    size_t size = strlen(module->name.text) + 3;
    char* text = jz_check_new_static(checker, char, size);
    snprintf(text, size, "<%s>", module->name.text);
    name = text;
  }

  jz_hir_function* function =
    jz_check_add_function(checker, name, jz_node_token(module->root));
  function->type = jz_check_require(
    checker, jz_type_function(checker->types_table, (jz_type_list){0},
                              &jz_type_void));
  checker->matches = NULL;
  checker->state = (jz_state){0};
  function->body = jz_check_statements(checker, module->root);
  function->matches = checker->matches;
  return function;
}

static jz_stmt*
jz_check_call_module(jz_checker* checker,
                     const jz_hir_function* function,
                     const jz_token* token)
{
  jz_stmt* stmt = jz_stmt_new(checker, JZ_STMT_EXPRESSION, token);
  stmt->value = jz_expr_new_call(checker, token, function, &jz_type_void);
  stmt->line = 0; /* Nobody wrote it, so a debugger shouldn't stop there */
  return stmt;
}

/* An inline struct has a name for every value in it */
static void
jz_check_name_global(jz_checker* checker,
                     const char** names,
                     const char* name,
                     const jz_type* type)
{
  names[0] = name;
  if (!jz_type_is_flat(type)) {
    return;
  }

  const jz_struct_info* info = type->struct_info;
  for (size_t i = 0; i < info->fields.count; ++i) {
    const jz_field* field = &info->fields.items[i];
    jz_check_name_global(checker, names + jz_struct_offset(info, i),
                         jz_check_join_name(checker, name, field->name.text),
                         field->type);
  }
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

  const jz_module* module = modules;
  for (; module; module = module->next) {
    jz_check_declare_types(checker, module);
  }

  const jz_token* start = jz_node_token(script->root);
  jz_check_declare_builtins(checker, start);

  jz_program* program = checker->program;
  program->structs =
    jz_check_new_static(checker, const jz_struct_info*, program->struct_count);
  jz_enum_decl* enum_decl = checker->enums;
  for (; enum_decl; enum_decl = enum_decl->next) {
    checker->module = enum_decl->module;
    jz_check_enum_params(checker, enum_decl);
  }
  jz_struct_decl* struct_decl = checker->structs;
  for (; struct_decl; struct_decl = struct_decl->next) {
    program->structs[struct_decl->info->index] = struct_decl->info;
    checker->module = struct_decl->module;
    jz_check_fields(checker, struct_decl);
  }
  for (struct_decl = checker->structs; struct_decl;
       struct_decl = struct_decl->next) {
    jz_check_layout(checker, struct_decl);
  }
  program->enums =
    jz_check_new_static(checker, const jz_enum_info*, program->enum_count);
  for (enum_decl = checker->enums; enum_decl; enum_decl = enum_decl->next) {
    program->enums[enum_decl->index] = enum_decl->info;
    checker->module = enum_decl->module;
    jz_check_enum_values(checker, enum_decl);
  }
  jz_check_enum_param_uses(checker);

  for (module = modules; module; module = module->next) {
    jz_check_declare_functions(checker, module);
  }

  jz_stmt* calls = NULL;
  jz_stmt** last_call = &calls;
  for (module = modules; module != script; module = module->next) {
    const jz_hir_function* function = jz_check_module(checker, module);
    if (!function->body) {
      checker->functions = function->next;
      --checker->function_count;
    } else {
      *last_call = jz_check_call_module(checker, function, start);
      last_call = &(*last_call)->next;
    }
  }

  jz_hir_function* main = jz_check_module(checker, script);
  *last_call = main->body;
  main->body = calls;

  jz_generic* generic = checker->generics;
  for (; generic; generic = generic->next) {
    if (generic->body) {
      jz_check_pattern_body(checker, generic);
    }
  }

  /* Calls of generic functions add more of them on the way */
  const jz_pending_body* body = checker->bodies;
  for (; body; body = body->next) {
    jz_check_body(checker, body);
  }

  program->global_count = checker->global_count;
  program->global_names =
    jz_check_new_static(checker, const char*, checker->global_count);
  program->global_types =
    jz_check_new_static(checker, const jz_type*, checker->global_count);
  const jz_symbol* symbol = checker->symbols;
  for (; symbol; symbol = symbol->next) {
    if (symbol->kind == JZ_SYMBOL_GLOBAL) {
      const char* package = symbol->module->package->name.text;
      const char* name = symbol->global->name.text;
      program->global_types[symbol->global->index] = symbol->global->type;
      jz_check_name_global(
        checker, &program->global_names[symbol->global->index],
        package ? jz_check_join_name(checker, package, name) : name,
        symbol->global->type);
    }
  }

  out->functions = jz_check_reverse_functions(checker->functions);
  out->function_count = checker->function_count;
  out->main = main;
}

bool
jz_check(jz_arena* arena,
         jz_reporter* reporter,
         const jz_module* modules,
         jz_names* names,
         jz_program* program,
         jz_hir_program* out)
{
  program->types.arena = &program->arena;

  jz_checker checker = {
    .arena = arena,
    .reporter = reporter,
    .names = names,
    .program = program,
    .types_table = &program->types,
  };
  checker.last_body = &checker.bodies;
  checker.last_generic = &checker.generics;
  checker.last_struct = &checker.structs;
  checker.last_enum = &checker.enums;

  if (setjmp(checker.out_of_memory)) {
    jz_report_out_of_memory(reporter);
    return false;
  }

  jz_check_program(&checker, modules, out);
  return checker.error_count == 0;
}
