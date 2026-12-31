#pragma once

#include "jz_arena.h"
#include "jz_name.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct jz_type jz_type;

typedef struct
{
  const jz_type** items;
  size_t count;
} jz_type_list;

/* Of a struct, or a value of an enum member */
typedef struct
{
  jz_name name;
  const jz_type* type;
} jz_field;

typedef struct
{
  jz_field* items;
  size_t count;
} jz_field_list;

typedef struct
{
  jz_name name;
  size_t index;
  bool external;
  jz_field_list fields;
} jz_struct_info;

typedef struct jz_enum_info jz_enum_info;

/* Values point to these, so a member has to know its enum */
typedef struct
{
  const jz_enum_info* info;
  jz_name name;
  jz_field_list values;
} jz_enum_member;

struct jz_enum_info
{
  jz_name name;
  bool has_values; /* Whether any member does */
  size_t member_count;
  jz_enum_member* members;
};

typedef enum
{
  JZ_TYPE_ERROR, /* Already reported, so it fits everywhere */
  JZ_TYPE_VOID,
  JZ_TYPE_NULL,
  JZ_TYPE_BOOL,
  JZ_TYPE_INT,
  JZ_TYPE_FLOAT,
  JZ_TYPE_STRING,
  JZ_TYPE_EMPTY_ARRAY,
  JZ_TYPE_EMPTY_DICT,
  JZ_TYPE_ARRAY,
  JZ_TYPE_DICT,
  JZ_TYPE_OPTIONAL,
  JZ_TYPE_FUNCTION,
  JZ_TYPE_STRUCT,
  JZ_TYPE_ENUM,
  JZ_TYPE_PARAM, /* The T of a generic function, only while checking it */
} jz_type_kind;

struct jz_type
{
  jz_type_kind kind;
  const jz_type* next;
  union
  {
    const jz_type* element;
    struct
    {
      const jz_type* key;
      const jz_type* value;
    } dict;
    struct
    {
      jz_type_list params;
      const jz_type* result;
    } function;
    const jz_struct_info* struct_info;
    const jz_enum_info* enum_info;
    jz_name param;
  };
};

extern const jz_type jz_type_error;
extern const jz_type jz_type_void;
extern const jz_type jz_type_null;
extern const jz_type jz_type_bool;
extern const jz_type jz_type_int;
extern const jz_type jz_type_float;
extern const jz_type jz_type_string;
extern const jz_type jz_type_empty_array;
extern const jz_type jz_type_empty_dict;

/*
 * Equal types are the same pointer. Everything below that takes a table
 * returns NULL when it runs out of memory.
 */
typedef struct
{
  jz_arena* arena;
  const jz_type* types;
} jz_type_table;

const jz_type*
jz_type_array(jz_type_table* table, const jz_type* element);

const jz_type*
jz_type_dict(jz_type_table* table, const jz_type* key, const jz_type* value);

const jz_type*
jz_type_optional(jz_type_table* table, const jz_type* element);

const jz_type*
jz_type_function(jz_type_table* table,
                 jz_type_list params,
                 const jz_type* result);

const jz_type*
jz_type_struct(jz_type_table* table, const jz_struct_info* info);

const jz_type*
jz_type_enum(jz_type_table* table, const jz_enum_info* info);

/* Whether both have the same types in the same order */
bool
jz_type_list_same(jz_type_list a, jz_type_list b);

/* Values are immutable, so arrays and dictionaries are covariant */
bool
jz_type_assignable(const jz_type* from, const jz_type* to);

bool
jz_type_join(jz_type_table* table,
             const jz_type* a,
             const jz_type* b,
             const jz_type** out);

bool
jz_type_is_known(const jz_type* type);

bool
jz_type_is_counted(const jz_type* type);

const char*
jz_type_format(const jz_type* type, char* buffer, size_t size);
