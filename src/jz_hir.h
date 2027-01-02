#pragma once

#include "jz_types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The checked program: names are resolved, every expression has a type, and
 * named arguments, methods and defaults are ordinary calls. The checker builds
 * it from the syntax tree, the compiler turns it into bytecode.
 */

typedef struct jz_expr jz_expr;
typedef struct jz_stmt jz_stmt;
typedef struct jz_hir_function jz_hir_function;

enum
{
  JZ_VARIABLE_GLOBAL = 1 << 0,   /* Functions can't use it */
  JZ_VARIABLE_ASSIGNED = 1 << 1, /* After its declaration */
  JZ_VARIABLE_CAPTURED = 1 << 2, /* A copy that belongs to a closure */
  JZ_VARIABLE_BOXED = 1 << 3,    /* An inline struct that stays an object */
  JZ_VARIABLE_SPREAD = 1 << 4,   /* A larger struct, or an array, that is in
                                    registers */
  JZ_VARIABLE_WHOLE = 1 << 5,    /* An array that has to be an object */
};

typedef struct
{
  jz_name name;
  const jz_type* type;
  uint32_t index;
  uint8_t flags;
  /* The rest belongs to the compiler, and only locals use it */
  uint16_t reg;
  uint16_t item_count; /* Only for an array in registers */
  uint32_t borrow_count;
  uint32_t moved_in; /* The region that moved it, or zero */
  uint32_t debug_index; /* In the locals of the function plus one */
  int64_t box_gain;  /* What it saves to have a struct boxed */
} jz_variable;

/* Whether the variable is spread over registers */
static inline bool
jz_variable_is_flat(const jz_variable* variable)
{
  return jz_type_is_flat(variable->type)
         ? !(variable->flags & JZ_VARIABLE_BOXED)
         : (variable->flags & JZ_VARIABLE_SPREAD) != 0;
}

/* The number of registers that the variable takes */
static inline size_t
jz_variable_width(const jz_variable* variable)
{
  if (!jz_variable_is_flat(variable)) {
    return 1;
  }

  return variable->type->kind == JZ_TYPE_ARRAY
         ? variable->item_count
         : variable->type->struct_info->width;
}

typedef enum
{
  JZ_EXPR_ERROR,
  JZ_EXPR_NULL,
  JZ_EXPR_BOOL,
  JZ_EXPR_INT,
  JZ_EXPR_FLOAT,
  JZ_EXPR_STRING,
  JZ_EXPR_ENUM,
  JZ_EXPR_VARIANT, /* A member of an enum with its values */
  JZ_EXPR_FUNCTION,
  JZ_EXPR_CLOSURE,
  JZ_EXPR_LOCAL,
  JZ_EXPR_GLOBAL,
  JZ_EXPR_NOT,
  JZ_EXPR_NEGATE,
  JZ_EXPR_CONVERT,
  JZ_EXPR_WIDEN, /* A struct as an optional one */
  JZ_EXPR_BINARY,
  JZ_EXPR_AND,
  JZ_EXPR_OR,
  JZ_EXPR_COALESCE,
  JZ_EXPR_FIELD,
  JZ_EXPR_INDEX,
  JZ_EXPR_CALL,
  JZ_EXPR_MATCH,
  JZ_EXPR_STRUCT,
  JZ_EXPR_ARRAY,
  JZ_EXPR_DICT,
} jz_expr_kind;

typedef enum
{
  JZ_BINARY_ADD,
  JZ_BINARY_SUB,
  JZ_BINARY_MUL,
  JZ_BINARY_DIV,
  JZ_BINARY_MOD,
  JZ_BINARY_EQ,
  JZ_BINARY_NE,
  JZ_BINARY_LT,
  JZ_BINARY_LE,
  JZ_BINARY_GT,
  JZ_BINARY_GE,
} jz_binary_op;

/* Listed in the order they are evaluated */
typedef struct
{
  jz_expr* value;
  size_t slot;
} jz_call_arg;

typedef struct
{
  const uint8_t* path; /* Field indices, more than one for nested fields */
  size_t path_length;
  jz_expr* value;
} jz_field_init;

typedef struct
{
  bool spread;
  jz_expr* key;
  jz_expr* value;
} jz_collection_item;

typedef enum
{
  JZ_PATTERN_MEMBER,
  JZ_PATTERN_VALUE,
  JZ_PATTERN_NULL,
  JZ_PATTERN_WILDCARD,
} jz_pattern_kind;

typedef struct
{
  jz_pattern_kind kind;
  uint32_t line;
  const jz_enum_member* member; /* Only for JZ_PATTERN_MEMBER */
  jz_variable** locals;         /* One for each value, NULL for `_` */
  jz_expr* literal;             /* Only for JZ_PATTERN_VALUE */
  jz_expr* value;
  jz_stmt* body; /* Instead of a value. In an expression, it never ends */
} jz_match_arm;

/* The arms handle everything that the subject can be, and `_` comes last */
typedef struct jz_match
{
  jz_expr* subject;
  jz_match_arm* arms;
  size_t arm_count;
  struct jz_match* next; /* Of the same function */
} jz_match;

struct jz_expr
{
  jz_expr_kind kind;
  uint32_t line;
  const jz_type* type;
  union
  {
    bool boolean;
    int32_t i32;
    float f32;
    const char* string;
    size_t member;
    const jz_hir_function* function;
    struct
    {
      const jz_hir_function* function;
      jz_expr** captures; /* Variables, as many as the function captures */
    } closure;
    struct
    {
      jz_variable* variable;
      bool is_last_use; /* Found by the compiler */
    };
    jz_expr* operand;
    struct
    {
      jz_binary_op op;
      jz_expr* lhs;
      jz_expr* rhs;
    } binary; /* Also for and, or, and coalesce */
    struct
    {
      jz_expr* object;
      size_t field;
      bool can_take; /* An update replaces it, found by the compiler */
      bool is_late;  /* See jz_is_read_late, found by the compiler */
    } field;
    struct
    {
      jz_expr* object;
      jz_expr* index;
    } index;
    struct
    {
      const jz_hir_function* function; /* NULL to call the callee */
      jz_expr* callee;
      jz_call_arg* args;
      size_t arg_count;
      const jz_enum_member* member; /* Only for a variant */
    } call;
    jz_match* match;
    struct
    {
      jz_expr* base;
      jz_field_init* inits;
      size_t init_count;
    } structure;
    struct
    {
      jz_collection_item* items;
      size_t item_count;
    } collection;
  };
};

/* The type of a field. The expression has another one where it can't be null */
static inline const jz_type*
jz_declared_type(const jz_expr* expr)
{
  const jz_struct_info* info = expr->field.object->type->struct_info;
  return info->fields.items[expr->field.field].type;
}

#define JZ_DEFERRED_FIELDS_MAX 16

/*
 * Reading a local has no side effects. An update like `T { ..local, x: 1 }`
 * does it after the new values, which often use the local too. That is what
 * makes it the last use.
 */
static inline bool
jz_is_deferred_update(const jz_expr* expr)
{
  return expr->structure.base && expr->structure.base->kind == JZ_EXPR_LOCAL
      && expr->structure.init_count <= JZ_DEFERRED_FIELDS_MAX;
}

/*
 * The same goes for the arguments of a call, like in `a.with(0, a[1])`. Those
 * that only read a local, or a field that an update replaces, come after the
 * others.
 */
static inline bool
jz_is_read_late(const jz_expr* expr)
{
  return expr->kind == JZ_EXPR_LOCAL
      || (expr->kind == JZ_EXPR_FIELD && expr->field.is_late);
}

/* And for `[..a, a[0]]`, where the first item comes after the others */
static inline bool
jz_is_deferred_extension(const jz_expr* expr)
{
  size_t count = expr->collection.item_count;
  return count > 1 && count <= JZ_DEFERRED_FIELDS_MAX
      && expr->collection.items[0].spread
      && jz_is_read_late(expr->collection.items[0].value);
}

typedef enum
{
  JZ_STMT_EXPRESSION,
  JZ_STMT_LET_LOCAL,
  JZ_STMT_LET_GLOBAL,
  JZ_STMT_ASSIGN_LOCAL,
  JZ_STMT_ASSIGN_GLOBAL,
  JZ_STMT_RETURN,
  JZ_STMT_IF,
  JZ_STMT_MATCH,
  JZ_STMT_WHILE,
  JZ_STMT_FOR,
  JZ_STMT_BREAK,
  JZ_STMT_CONTINUE,
} jz_stmt_kind;

struct jz_stmt
{
  jz_stmt_kind kind;
  uint32_t line;
  jz_stmt* next;
  jz_expr* value; /* The condition of if and while, and what for goes through */
  /*
   * The value of an assignment to a global can use the old value through a
   * local. The old value moves there first, so updates can happen in place.
   */
  jz_variable* local;
  jz_variable* global;
  jz_variable* index; /* Counts the rounds of a for loop, can be NULL */
  jz_variable* key;   /* Only for a loop over a dictionary */
  jz_stmt* body;
  jz_stmt* otherwise;
  jz_match* match;
};

struct jz_hir_function
{
  const char* name;
  const char* host_name; /* Without the types, only for external functions */
  const jz_name* type_args;
  jz_type_list types; /* The same as in `type_args` */
  size_t type_arg_count;
  struct jz_generic* generic; /* Set when it can't run, only its copies can */
  size_t index;
  const char* file; /* NULL for the script itself */
  uint32_t line;
  uint32_t column;
  bool external;
  bool can_find;   /* By its name, neither closures nor what Jazz adds itself */
  bool is_closure; /* Written inside of an expression, also without captures */
  const jz_type* type;
  jz_variable* params;    /* As many as its type has */
  jz_variable** captures; /* Only closures have them */
  size_t capture_count;
  jz_stmt* body;
  jz_match* matches; /* All of them, also the ones inside expressions */
  jz_hir_function* next;
};

/* A call that knows the function, so that inline structs stay flat */
static inline bool
jz_is_direct_call(const jz_expr* expr)
{
  return expr->kind == JZ_EXPR_CALL && expr->call.function
      && !expr->call.function->external;
}

typedef struct
{
  jz_hir_function* functions;
  size_t function_count;
  const jz_hir_function* main;
} jz_hir_program;
