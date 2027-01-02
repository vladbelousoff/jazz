#pragma once

#include "jz.h"
#include "jz_types.h"
#include "jz_util.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef enum
{
  JZ_TAG_UNSET,
  JZ_TAG_NULL,
  JZ_TAG_BOOL,
  JZ_TAG_INT,
  JZ_TAG_FLOAT,
  JZ_TAG_ENUM,
  JZ_TAG_FUNCTION,
  JZ_TAG_BORROWED, /* An object that isn't counted, only in registers */
  /* Everything from here on is a reference-counted object */
  JZ_TAG_STRING,
  JZ_TAG_ARRAY,
  JZ_TAG_DICT,
  JZ_TAG_CLOSURE, /* Functions that capture nothing are JZ_TAG_FUNCTION */
  JZ_TAG_VARIANT, /* Members of enums without values are JZ_TAG_ENUM */
  JZ_TAG_STRUCT,
} jz_tag;

#define JZ_NONCE_BITS 28
#define JZ_NONCE_MAX  (((uint32_t)1 << JZ_NONCE_BITS) - 1)

static_assert(sizeof(jz_value) == 8, "jz_value must take 64 bits");
static_assert(JZ_TAG_STRUCT < 16, "The tag of jz_value has 4 bits");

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
  size_t capacity;
  uint32_t hash;     /* Zero until it is needed */
  size_t char_count; /* The same */
  size_t char_index; /* The character that was read last, and where it starts */
  size_t char_offset;
  char data[];
} jz_string_object;

typedef struct
{
  jz_object object;
  size_t count;
  size_t capacity;
  jz_value* items;  /* Points to `first` until the array grows */
  jz_value first[]; /* In the same allocation, so small arrays are fast */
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

struct jz_function;

typedef struct
{
  jz_object object;
  const struct jz_function* function;
  size_t count;
  jz_value captures[];
} jz_closure_object;

typedef struct
{
  jz_object object;
  const jz_enum_member* member;
  jz_value values[];
} jz_variant_object;

/* What all structs start with, `info` tells whether it is an external one */
typedef struct
{
  jz_object object;
  const jz_struct_info* info;
  uint32_t index;
} jz_instance;

typedef struct
{
  jz_instance base;
  jz_value fields[];
} jz_struct_object;

typedef struct
{
  jz_instance base;
  void* pointer;
  void* owner; /* What `release` gets instead of the pointer, or NULL */
  void (*release)(void* pointer);
} jz_external_object;

/* The nonce changes when the instance is destroyed */
typedef struct
{
  jz_instance* instance;
  uint32_t nonce;
  uint32_t next_free;
} jz_struct_slot;

/* The free slots are a list of indices plus one, which ends with zero */
typedef struct
{
  jz_struct_slot* slots;
  size_t capacity;
  uint32_t count;
  uint32_t first_free;
  uint32_t live_count;
  uint32_t releasing; /* Functions of the host that release an object */
} jz_struct_table;

/* Threads don't share values, so this needs no lock */
extern JZ_THREAD_LOCAL jz_struct_table jz_structs;

void
jz_object_destroy(jz_object* object);

/* Frees the table, unless the host still holds a struct */
void
jz_structs_trim(void);

/* Addresses have up to 57 bits on the supported platforms, and 60 fit */
static inline jz_value
jz_value_from_pointer(jz_tag tag, const void* pointer)
{
  uint64_t address = (uintptr_t)pointer;
  assert(address >> (32 + JZ_NONCE_BITS) == 0);
  return (jz_value){
    .tag = tag,
    .nonce = (uint32_t)(address >> 32) & JZ_NONCE_MAX,
    .index = (uint32_t)address,
  };
}

/* For all tags from JZ_TAG_ENUM on, except for structs */
static inline void*
jz_value_pointer(jz_value value)
{
  return (void*)(uintptr_t)((uint64_t)value.nonce << 32 | value.index);
}

/* Whether both are the same object, function or member of an enum */
static inline bool
jz_value_same(jz_value a, jz_value b)
{
  return a.tag == b.tag && a.nonce == b.nonce && a.index == b.index;
}

static inline jz_variant_object*
jz_value_variant(jz_value value)
{
  return jz_value_pointer(value);
}

/* For everything that has an enum type */
static inline const jz_enum_member*
jz_value_enum(jz_value value)
{
  return value.tag == JZ_TAG_VARIANT ? jz_value_variant(value)->member
                                     : jz_value_pointer(value);
}

static inline uint32_t
jz_value_enum_index(jz_value value)
{
  const jz_enum_member* member = jz_value_enum(value);
  return (uint32_t)(member - member->info->members);
}

/* Returns NULL when the instance is gone, which only a host can cause */
static inline jz_instance*
jz_value_instance(jz_value value)
{
  const jz_struct_table* table = &jz_structs;
  if (value.index >= table->count
      || table->slots[value.index].nonce != value.nonce) {
    return NULL;
  }

  return table->slots[value.index].instance;
}

/* For values that belong to a script, whose instances can't be gone */
static inline jz_struct_object*
jz_value_struct(jz_value value)
{
  assert(jz_value_instance(value));
  return (jz_struct_object*)jz_structs.slots[value.index].instance;
}

static inline jz_external_object*
jz_value_external(jz_value value)
{
  return (jz_external_object*)jz_value_instance(value);
}

static inline bool
jz_value_is_object(jz_value value)
{
  return value.tag >= JZ_TAG_STRING;
}

/* Returns NULL for simple values, and for structs that are gone */
static inline jz_object*
jz_value_object(jz_value value)
{
  if (!jz_value_is_object(value)) {
    return NULL;
  }

  return value.tag == JZ_TAG_STRUCT ? (jz_object*)jz_value_instance(value)
                                    : jz_value_pointer(value);
}

static inline jz_value
jz_value_copy(jz_value value)
{
  jz_object* object = jz_value_object(value);
  if (object) {
    ++object->count;
  }

  return value;
}

/* Something else has to keep the object alive and unchanged */
static inline jz_value
jz_value_borrow(jz_value value)
{
  value.tag = JZ_TAG_BORROWED;
  return value;
}

static inline jz_value
jz_value_take(jz_value* value)
{
  jz_value taken = *value;
  *value = (jz_value){.tag = JZ_TAG_NULL};
  return taken;
}

static inline void
jz_value_clear(jz_value* value)
{
  jz_object* object = jz_value_object(*value);
  if (object) {
    value->tag = JZ_TAG_NULL;
    if (--object->count == 0) {
      jz_object_destroy(object);
    }
  }
}

static inline jz_string_object*
jz_value_string(jz_value value)
{
  return jz_value_pointer(value);
}

static inline jz_array_object*
jz_value_array(jz_value value)
{
  return jz_value_pointer(value);
}

static inline jz_dict_object*
jz_value_dict(jz_value value)
{
  return jz_value_pointer(value);
}

static inline jz_closure_object*
jz_value_closure(jz_value value)
{
  return jz_value_pointer(value);
}

/* For everything that has a function type */
static inline const struct jz_function*
jz_value_function(jz_value value)
{
  return value.tag == JZ_TAG_CLOSURE ? jz_value_closure(value)->function
                                     : jz_value_pointer(value);
}

static inline bool
jz_string_equal(jz_value a, jz_value b)
{
  const jz_string_object* left = jz_value_string(a);
  const jz_string_object* right = jz_value_string(b);
  return left == right
      || (left->length == right->length
          && memcmp(left->data, right->data, left->length) == 0);
}

/* By characters. Returns less than, equal to or greater than zero */
int
jz_string_compare(jz_value a, jz_value b);

bool
jz_string_concat(jz_value a, jz_value b, jz_value* out);

/*
 * The functions that change an object copy it first when it is shared. They
 * return false when they run out of memory. Stored values are taken over on
 * success only.
 */
bool
jz_string_append(jz_value* string, jz_value other);

/* Nothing else can use the string */
bool
jz_string_extend(jz_value* string, const char* text, size_t length);

/* In characters, not in bytes */
size_t
jz_string_count(jz_value string);

/*
 * Makes a string with one character. The index must be in range. This is fast
 * for ASCII, and for characters that are close to the last one.
 */
bool
jz_string_char(jz_value string, size_t index, jz_value* out);

/*
 * A part of the string, or of the array. Indices outside of it mean its start
 * or its end. The array changes in place if nothing else uses it.
 */
bool
jz_string_slice(jz_value string, int32_t start, int32_t end, jz_value* out);

bool
jz_array_slice(jz_value* array, int32_t start, int32_t end);

/* Return false unless all of the text is a number in range */
bool
jz_text_to_int(const char* text, size_t length, int32_t* out);

/* The text has to be null-terminated */
bool
jz_text_to_float(const char* text, size_t length, float* out);

bool
jz_array_new(size_t capacity, jz_value* out);

/* Copies the array when it is shared, and makes room for more items */
bool
jz_array_make_unique(jz_value* array, size_t extra);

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

/* Keeps the order of the others. Nothing happens if the key is missing */
bool
jz_dict_remove(jz_value* dict, jz_value key);

/* The result is borrowed, and NULL when the key is missing */
const jz_value*
jz_dict_get(jz_value dict, jz_value key);

/* Takes over the captured values, and leaves null in their place */
bool
jz_closure_new(const struct jz_function* function,
               jz_value* captures,
               jz_value* out);

/* Leaves the values unset */
bool
jz_variant_new(const jz_enum_member* member, jz_value* out);

/* Takes over the values, and leaves null in their place */
bool
jz_variant_make(const jz_enum_member* member, jz_value* values, jz_value* out);

/* The opposite, the variant is gone afterwards */
void
jz_variant_unpack(jz_value* variant, jz_value* values);

bool
jz_variant_make_unique(jz_value* value);

bool
jz_struct_new(const jz_struct_info* info, jz_value* out);

/* Takes over the values of all fields, and leaves null in their place */
bool
jz_struct_make(const jz_struct_info* info, jz_value* fields, jz_value* out);

bool
jz_struct_make_unique(jz_value* value);

/*
 * Makes an object of an inline struct that is spread over `values`, which can
 * include `out`. Inline structs inside of it become objects too.
 */
bool
jz_struct_box(const jz_struct_info* info,
              const jz_value* values,
              jz_value* out);

/* The opposite, but the object stays as it is */
void
jz_struct_unbox(jz_value value, jz_value* values);

bool
jz_external_new(const jz_struct_info* info,
                void* pointer,
                void* owner,
                void (*release)(void* pointer),
                jz_value* out);

/* Returns false when the values are nested too deeply to compare */
bool
jz_value_equal(jz_value a, jz_value b, bool* equal);

bool
jz_value_fits(jz_value value, const jz_type* type);

/* Strings stay as they are. Arrays, dictionaries and structs become JSON */
JZ_API bool
jz_value_to_string(jz_value value, jz_value* out);

/*
 * Checks the text for `format`: every `{}` needs a value, and other braces are
 * doubled. Otherwise it writes what is wrong.
 */
bool
jz_format_check(const char* text,
                size_t length,
                size_t value_count,
                char* error,
                size_t error_size);

/*
 * The text must have passed the check. What is done after a failure belongs to
 * the caller.
 */
bool
jz_value_format(jz_value text, const jz_array_object* values, jz_value* out);

/*
 * Prints the value and then `end` with a single write to the stream, so that
 * threads can't break up each other's output.
 */
bool
jz_value_print(FILE* stream, jz_value value, const char* end);
