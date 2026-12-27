#pragma once

#include "jz.h"
#include "jz_types.h"

#include <stdio.h>

typedef enum
{
  JZ_TAG_UNSET,
  JZ_TAG_NULL,
  JZ_TAG_BOOL,
  JZ_TAG_INT,
  JZ_TAG_FLOAT,
  JZ_TAG_ENUM,
  JZ_TAG_FUNCTION,
  /* Everything from here on is a reference-counted object */
  JZ_TAG_STRING,
  JZ_TAG_ARRAY,
  JZ_TAG_DICT,
  JZ_TAG_STRUCT,
  JZ_TAG_HANDLE,
} jz_tag;

typedef struct jz_object
{
  uint32_t count;
  uint32_t tag;
  struct jz_object* next;
} jz_object;

typedef struct
{
  jz_object object;
  size_t length;
  char data[];
} jz_string_object;

typedef struct
{
  jz_object object;
  size_t count;
  size_t capacity;
  jz_value* items;
} jz_array_object;

typedef struct
{
  uint32_t hash;
  jz_value key;
  jz_value value;
} jz_dict_entry;

/* Keeps insertion order. The slots hold entry indices plus one */
typedef struct
{
  jz_object object;
  size_t count;
  size_t capacity;
  jz_dict_entry* entries;
  uint32_t* slots;
  size_t slot_count;
} jz_dict_object;

typedef struct
{
  jz_object object;
  const jz_struct_info* info;
  jz_value fields[];
} jz_struct_object;

typedef struct
{
  jz_object object;
  const jz_struct_info* info;
  void* pointer;
  void (*release)(void* pointer);
} jz_handle_object;

void
jz_object_destroy(jz_object* object);

static inline bool
jz_value_is_object(jz_value value)
{
  return value.tag >= JZ_TAG_STRING;
}

static inline jz_value
jz_value_copy(jz_value value)
{
  if (jz_value_is_object(value)) {
    ++((jz_object*)value.object)->count;
  }

  return value;
}

static inline jz_value
jz_value_take(jz_value* value)
{
  jz_value taken = *value;
  value->tag = JZ_TAG_NULL;
  return taken;
}

static inline void
jz_value_clear(jz_value* value)
{
  if (jz_value_is_object(*value)) {
    jz_object* object = value->object;
    value->tag = JZ_TAG_NULL;
    if (--object->count == 0) {
      jz_object_destroy(object);
    }
  }
}

static inline jz_string_object*
jz_value_string(jz_value value)
{
  return value.object;
}

static inline jz_array_object*
jz_value_array(jz_value value)
{
  return value.object;
}

static inline jz_dict_object*
jz_value_dict(jz_value value)
{
  return value.object;
}

static inline jz_struct_object*
jz_value_struct(jz_value value)
{
  return value.object;
}

bool
jz_string_concat(jz_value a, jz_value b, jz_value* out);

/*
 * The functions that change an object copy it first when it is shared. They
 * return false when they run out of memory. Stored values are taken over on
 * success only.
 */
bool
jz_array_new(size_t capacity, jz_value* out);

bool
jz_array_append(jz_value* array, jz_value value);

bool
jz_array_extend(jz_value* array, jz_value other);

bool
jz_dict_new(jz_value* out);

bool
jz_dict_set(jz_value* dict, jz_value key, jz_value value);

bool
jz_dict_extend(jz_value* dict, jz_value other);

/* The result is borrowed, and NULL when the key is missing */
const jz_value*
jz_dict_get(jz_value dict, jz_value key);

bool
jz_struct_new(const jz_struct_info* info, jz_value* out);

bool
jz_struct_make_unique(jz_value* value);

bool
jz_handle_new(const jz_struct_info* info,
              void* pointer,
              void (*release)(void* pointer),
              jz_value* out);

/* Returns false when the values are nested too deeply to compare */
bool
jz_value_equal(jz_value a, jz_value b, bool* equal);

bool
jz_value_fits(jz_value value, const jz_type* type);

/* Strings stay as they are. Arrays, dictionaries and structs become JSON */
bool
jz_value_to_string(jz_value value, jz_value* out);

/*
 * These print the same text with a single write to the stream, so that threads
 * can't break up each other's output.
 */
bool
jz_value_print(FILE* stream, jz_value value);

bool
jz_value_println(FILE* stream, jz_value value);
