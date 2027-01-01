#include "jz_types.h"

#include "jz_utf8.h"

#include <string.h>

const jz_type jz_type_error = {.kind = JZ_TYPE_ERROR};
const jz_type jz_type_void = {.kind = JZ_TYPE_VOID};
const jz_type jz_type_null = {.kind = JZ_TYPE_NULL};
const jz_type jz_type_bool = {.kind = JZ_TYPE_BOOL};
const jz_type jz_type_int = {.kind = JZ_TYPE_INT};
const jz_type jz_type_float = {.kind = JZ_TYPE_FLOAT};
const jz_type jz_type_string = {.kind = JZ_TYPE_STRING};
const jz_type jz_type_empty_array = {.kind = JZ_TYPE_EMPTY_ARRAY};
const jz_type jz_type_empty_dict = {.kind = JZ_TYPE_EMPTY_DICT};

bool
jz_type_list_same(jz_type_list a, jz_type_list b)
{
  if (a.count != b.count) {
    return false;
  }

  for (size_t i = 0; i < a.count; ++i) {
    if (a.items[i] != b.items[i]) {
      return false;
    }
  }

  return true;
}

static bool
jz_type_same(const jz_type* a, const jz_type* b)
{
  if (a->kind != b->kind) {
    return false;
  }

  switch (a->kind) {
    case JZ_TYPE_ARRAY:
    case JZ_TYPE_OPTIONAL:
      return a->element == b->element;
    case JZ_TYPE_DICT:
      return a->dict.key == b->dict.key && a->dict.value == b->dict.value;
    case JZ_TYPE_FUNCTION:
      return a->function.result == b->function.result
          && jz_type_list_same(a->function.params, b->function.params);
    case JZ_TYPE_STRUCT:
      return a->struct_info == b->struct_info;
    case JZ_TYPE_ENUM:
      return a->enum_info == b->enum_info;
    default:
      return true;
  }
}

static const jz_type*
jz_type_intern(jz_type_table* table, const jz_type* wanted)
{
  for (const jz_type* type = table->types; type; type = type->next) {
    if (jz_type_same(type, wanted)) {
      return type;
    }
  }

  jz_type* type = jz_arena_alloc(table->arena, sizeof(*type));
  if (!type) {
    return NULL;
  }

  *type = *wanted;
  if (type->kind == JZ_TYPE_FUNCTION && type->function.params.count > 0) {
    size_t size = type->function.params.count * sizeof(jz_type*);
    const jz_type** params = jz_arena_alloc(table->arena, size);
    if (!params) {
      return NULL;
    }
    memcpy(params, wanted->function.params.items, size);
    type->function.params.items = params;
  }

  type->next = table->types;
  table->types = type;
  return type;
}

const jz_type*
jz_type_array(jz_type_table* table, const jz_type* element)
{
  if (element->kind == JZ_TYPE_ERROR) {
    return element;
  }

  const jz_type wanted = {.kind = JZ_TYPE_ARRAY, .element = element};
  return jz_type_intern(table, &wanted);
}

const jz_type*
jz_type_dict(jz_type_table* table, const jz_type* key, const jz_type* value)
{
  if (key->kind == JZ_TYPE_ERROR || value->kind == JZ_TYPE_ERROR) {
    return &jz_type_error;
  }

  const jz_type wanted = {
    .kind = JZ_TYPE_DICT,
    .dict = {.key = key, .value = value},
  };
  return jz_type_intern(table, &wanted);
}

const jz_type*
jz_type_optional(jz_type_table* table, const jz_type* element)
{
  if (element->kind == JZ_TYPE_ERROR || element->kind == JZ_TYPE_NULL
      || element->kind == JZ_TYPE_OPTIONAL) {
    return element;
  }

  const jz_type wanted = {.kind = JZ_TYPE_OPTIONAL, .element = element};
  return jz_type_intern(table, &wanted);
}

const jz_type*
jz_type_function(jz_type_table* table,
                 jz_type_list params,
                 const jz_type* result)
{
  const jz_type wanted = {
    .kind = JZ_TYPE_FUNCTION,
    .function = {.params = params, .result = result},
  };
  return jz_type_intern(table, &wanted);
}

const jz_type*
jz_type_struct(jz_type_table* table, const jz_struct_info* info)
{
  const jz_type wanted = {.kind = JZ_TYPE_STRUCT, .struct_info = info};
  return jz_type_intern(table, &wanted);
}

const jz_type*
jz_type_enum(jz_type_table* table, const jz_enum_info* info)
{
  const jz_type wanted = {.kind = JZ_TYPE_ENUM, .enum_info = info};
  return jz_type_intern(table, &wanted);
}

bool
jz_type_assignable(const jz_type* from, const jz_type* to)
{
  if (from == to || from->kind == JZ_TYPE_ERROR || to->kind == JZ_TYPE_ERROR) {
    return true;
  }

  switch (to->kind) {
    case JZ_TYPE_OPTIONAL:
      if (from->kind == JZ_TYPE_OPTIONAL) {
        return jz_type_assignable(from->element, to->element);
      }
      return from->kind == JZ_TYPE_NULL
          || jz_type_assignable(from, to->element);
    case JZ_TYPE_ARRAY:
      return from->kind == JZ_TYPE_EMPTY_ARRAY
          || (from->kind == JZ_TYPE_ARRAY
              && jz_type_assignable(from->element, to->element));
    case JZ_TYPE_DICT:
      return from->kind == JZ_TYPE_EMPTY_DICT
          || (from->kind == JZ_TYPE_DICT && from->dict.key == to->dict.key
              && jz_type_assignable(from->dict.value, to->dict.value));
    default:
      return false;
  }
}

bool
jz_type_join(jz_type_table* table,
             const jz_type* a,
             const jz_type* b,
             const jz_type** out)
{
  if (a->kind == JZ_TYPE_ERROR || b->kind == JZ_TYPE_ERROR) {
    *out = &jz_type_error;
    return true;
  }

  if (jz_type_assignable(a, b)) {
    *out = b;
    return true;
  }

  if (jz_type_assignable(b, a)) {
    *out = a;
    return true;
  }

  *out = NULL;
  if (a->kind == JZ_TYPE_NULL || b->kind == JZ_TYPE_NULL) {
    const jz_type* other = a->kind == JZ_TYPE_NULL ? b : a;
    if (other->kind != JZ_TYPE_VOID) {
      *out = jz_type_optional(table, other);
      return *out != NULL;
    }
    return true;
  }

  if (a->kind == JZ_TYPE_OPTIONAL || b->kind == JZ_TYPE_OPTIONAL) {
    const jz_type* element;
    const jz_type* a_value = a->kind == JZ_TYPE_OPTIONAL ? a->element : a;
    const jz_type* b_value = b->kind == JZ_TYPE_OPTIONAL ? b->element : b;
    if (!jz_type_join(table, a_value, b_value, &element)) {
      return false;
    }
    if (element) {
      *out = jz_type_optional(table, element);
      return *out != NULL;
    }
    return true;
  }

  if (a->kind == JZ_TYPE_ARRAY && b->kind == JZ_TYPE_ARRAY) {
    const jz_type* element;
    if (!jz_type_join(table, a->element, b->element, &element)) {
      return false;
    }
    if (element) {
      *out = jz_type_array(table, element);
      return *out != NULL;
    }
    return true;
  }

  if (a->kind == JZ_TYPE_DICT && b->kind == JZ_TYPE_DICT
      && a->dict.key == b->dict.key) {
    const jz_type* value;
    if (!jz_type_join(table, a->dict.value, b->dict.value, &value)) {
      return false;
    }
    if (value) {
      *out = jz_type_dict(table, a->dict.key, value);
      return *out != NULL;
    }
  }

  return true;
}

bool
jz_type_is_known(const jz_type* type)
{
  switch (type->kind) {
    case JZ_TYPE_NULL:
    case JZ_TYPE_EMPTY_ARRAY:
    case JZ_TYPE_EMPTY_DICT:
      return false;
    case JZ_TYPE_ARRAY:
    case JZ_TYPE_OPTIONAL:
      return jz_type_is_known(type->element);
    case JZ_TYPE_DICT:
      return jz_type_is_known(type->dict.value);
    default:
      return true;
  }
}

bool
jz_type_is_counted(const jz_type* type)
{
  switch (type->kind) {
    case JZ_TYPE_STRING:
    case JZ_TYPE_EMPTY_ARRAY:
    case JZ_TYPE_EMPTY_DICT:
    case JZ_TYPE_ARRAY:
    case JZ_TYPE_DICT:
    case JZ_TYPE_FUNCTION: /* It can be a closure */
      return true;
    case JZ_TYPE_STRUCT:
      return !jz_type_is_flat(type);
    case JZ_TYPE_ENUM:
      return type->enum_info->has_values;
    case JZ_TYPE_OPTIONAL:
      return jz_type_is_flat(type->element)
          || jz_type_is_counted(type->element);
    default:
      return false;
  }
}

size_t
jz_struct_offset(const jz_struct_info* info, size_t field)
{
  size_t offset = 0;
  for (size_t i = 0; i < field; ++i) {
    offset += jz_type_width(info->fields.items[i].type);
  }

  return offset;
}

typedef struct
{
  char* buffer;
  size_t size;
  size_t used;
} jz_type_writer;

static void
jz_type_put(jz_type_writer* writer, const char* text)
{
  size_t left = writer->size - writer->used;
  writer->used +=
    jz_utf8_format(writer->buffer + writer->used, left, "%s", text);
}

static void
jz_type_write(jz_type_writer* writer, const jz_type* type)
{
  switch (type->kind) {
    case JZ_TYPE_ERROR:
      jz_type_put(writer, "<error>");
      break;
    case JZ_TYPE_VOID:
      jz_type_put(writer, "nothing");
      break;
    case JZ_TYPE_NULL:
      jz_type_put(writer, "null");
      break;
    case JZ_TYPE_BOOL:
      jz_type_put(writer, "bool");
      break;
    case JZ_TYPE_INT:
      jz_type_put(writer, "int");
      break;
    case JZ_TYPE_FLOAT:
      jz_type_put(writer, "float");
      break;
    case JZ_TYPE_STRING:
      jz_type_put(writer, "string");
      break;
    case JZ_TYPE_EMPTY_ARRAY:
      jz_type_put(writer, "[]");
      break;
    case JZ_TYPE_EMPTY_DICT:
      jz_type_put(writer, "[:]");
      break;
    case JZ_TYPE_ARRAY:
      jz_type_put(writer, "[");
      jz_type_write(writer, type->element);
      jz_type_put(writer, "]");
      break;
    case JZ_TYPE_DICT:
      jz_type_put(writer, "[");
      jz_type_write(writer, type->dict.key);
      jz_type_put(writer, ": ");
      jz_type_write(writer, type->dict.value);
      jz_type_put(writer, "]");
      break;
    case JZ_TYPE_OPTIONAL:
      jz_type_put(writer, "?");
      jz_type_write(writer, type->element);
      break;
    case JZ_TYPE_FUNCTION:
      jz_type_put(writer, "(");
      for (size_t i = 0; i < type->function.params.count; ++i) {
        if (i > 0) {
          jz_type_put(writer, ", ");
        }
        jz_type_write(writer, type->function.params.items[i]);
      }
      jz_type_put(writer, ") -> ");
      jz_type_write(writer, type->function.result);
      break;
    case JZ_TYPE_STRUCT:
      jz_type_put(writer, type->struct_info->name.text);
      break;
    case JZ_TYPE_ENUM:
      jz_type_put(writer, type->enum_info->name.text);
      break;
    case JZ_TYPE_PARAM:
      jz_type_put(writer, type->param.text);
      break;
  }
}

const char*
jz_type_format(const jz_type* type, char* buffer, size_t size)
{
  jz_type_writer writer = {.buffer = buffer, .size = size};
  if (size > 0) {
    buffer[0] = 0;
    jz_type_write(&writer, type);
  }

  return buffer;
}
