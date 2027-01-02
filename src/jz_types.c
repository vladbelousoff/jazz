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
const jz_type jz_type_unknown = {.kind = JZ_TYPE_UNKNOWN};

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
      return a->enum_info == b->enum_info
          && jz_type_list_same(a->enum_args, b->enum_args);
    default:
      return true;
  }
}

/* The list can be a temporary one, so the type gets a copy */
static bool
jz_type_keep_list(jz_type_table* table, jz_type_list* list)
{
  if (list->count == 0) {
    return true;
  }

  size_t size = list->count * sizeof(jz_type*);
  const jz_type** items = jz_arena_alloc(table->arena, size);
  if (items) {
    memcpy(items, list->items, size);
    list->items = items;
  }

  return items != NULL;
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
  if ((type->kind == JZ_TYPE_FUNCTION
       && !jz_type_keep_list(table, &type->function.params))
      || (type->kind == JZ_TYPE_ENUM
          && !jz_type_keep_list(table, &type->enum_args))) {
    return NULL;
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
jz_type_enum(jz_type_table* table, const jz_enum_info* info, jz_type_list args)
{
  for (size_t i = 0; i < args.count; ++i) {
    if (args.items[i]->kind == JZ_TYPE_ERROR) {
      return &jz_type_error;
    }
  }

  const jz_type wanted = {
    .kind = JZ_TYPE_ENUM,
    .enum_info = info,
    .enum_args = args,
  };
  return jz_type_intern(table, &wanted);
}

const jz_type*
jz_type_resolve(const jz_type* type, const jz_type_scope** scope)
{
  while (type->kind == JZ_TYPE_PARAM && *scope) {
    type = (*scope)->args.items[type->param_index];
    *scope = (*scope)->outer;
  }

  return type;
}

bool
jz_type_matches(const jz_type* type,
                const jz_type* pattern,
                const jz_type_scope* scope)
{
  pattern = jz_type_resolve(pattern, &scope);
  if (type == pattern || pattern->kind == JZ_TYPE_PARAM) {
    return true;
  }

  /* `?T` is the same as T when that is optional */
  if (pattern->kind == JZ_TYPE_OPTIONAL) {
    const jz_type_scope* inner = scope;
    const jz_type* element = jz_type_resolve(pattern->element, &inner);
    if (element->kind == JZ_TYPE_OPTIONAL) {
      return jz_type_matches(type, element, inner);
    }
  }
  if (type->kind != pattern->kind) {
    return false;
  }

  switch (type->kind) {
    case JZ_TYPE_ARRAY:
    case JZ_TYPE_OPTIONAL:
      return jz_type_matches(type->element, pattern->element, scope);
    case JZ_TYPE_DICT:
      return type->dict.key == pattern->dict.key
          && jz_type_matches(type->dict.value, pattern->dict.value, scope);
    case JZ_TYPE_ENUM:
      if (type->enum_info != pattern->enum_info) {
        return false;
      }
      for (size_t i = 0; i < type->enum_args.count; ++i) {
        if (!jz_type_matches(type->enum_args.items[i],
                             pattern->enum_args.items[i], scope)) {
          return false;
        }
      }
      return true;
    case JZ_TYPE_FUNCTION: {
      jz_type_list params = type->function.params;
      if (params.count != pattern->function.params.count) {
        return false;
      }
      for (size_t i = 0; i < params.count; ++i) {
        if (!jz_type_matches(params.items[i],
                             pattern->function.params.items[i], scope)) {
          return false;
        }
      }
      return jz_type_matches(type->function.result, pattern->function.result,
                             scope);
    }
    default:
      return false;
  }
}

/* A type that isn't known yet can't be the one of a function inside */
static bool
jz_type_arg_fits(const jz_type* param, const jz_type* from, const jz_type* to)
{
  return from == to
      || ((param->param_use != JZ_PARAM_EXACT || !jz_type_is_known(from))
          && jz_type_assignable(from, to));
}

bool
jz_type_assignable(const jz_type* from, const jz_type* to)
{
  if (from == to || from->kind == JZ_TYPE_ERROR || to->kind == JZ_TYPE_ERROR
      || from->kind == JZ_TYPE_UNKNOWN) {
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
    case JZ_TYPE_ENUM:
      if (from->kind != JZ_TYPE_ENUM || from->enum_info != to->enum_info) {
        return false;
      }
      for (size_t i = 0; i < to->enum_args.count; ++i) {
        if (!jz_type_arg_fits(to->enum_info->params.items[i],
                              from->enum_args.items[i],
                              to->enum_args.items[i])) {
          return false;
        }
      }
      return true;
    default:
      return false;
  }
}

/* For two types of the same generic enum */
static bool
jz_type_join_enums(jz_type_table* table,
                   const jz_type* a,
                   const jz_type* b,
                   const jz_type** out)
{
  jz_type_list params = a->enum_info->params;
  size_t size = params.count * sizeof(jz_type*);
  const jz_type** args = jz_arena_alloc(table->arena, size);
  if (!args) {
    return false;
  }

  for (size_t i = 0; i < params.count; ++i) {
    const jz_type* param = params.items[i];
    const jz_type* first = a->enum_args.items[i];
    const jz_type* second = b->enum_args.items[i];
    if (jz_type_arg_fits(param, first, second)) {
      args[i] = second;
    } else if (jz_type_arg_fits(param, second, first)) {
      args[i] = first;
    } else if (param->param_use == JZ_PARAM_EXACT) {
      return true;
    } else if (!jz_type_join(table, first, second, &args[i])) {
      return false;
    } else if (!args[i]) {
      return true;
    }
  }

  *out =
    jz_type_enum(table, a->enum_info, (jz_type_list){args, params.count});
  return *out != NULL;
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
    return true;
  }

  if (a->kind == JZ_TYPE_ENUM && b->kind == JZ_TYPE_ENUM
      && a->enum_info == b->enum_info) {
    return jz_type_join_enums(table, a, b, out);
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
    case JZ_TYPE_UNKNOWN:
      return false;
    case JZ_TYPE_ARRAY:
    case JZ_TYPE_OPTIONAL:
      return jz_type_is_known(type->element);
    case JZ_TYPE_DICT:
      return jz_type_is_known(type->dict.value);
    case JZ_TYPE_ENUM:
      for (size_t i = 0; i < type->enum_args.count; ++i) {
        if (!jz_type_is_known(type->enum_args.items[i])) {
          return false;
        }
      }
      return true;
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
    case JZ_TYPE_PARAM:    /* It can be anything */
    case JZ_TYPE_UNKNOWN:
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
      jz_type_put(writer, ")");
      if (type->function.result->kind != JZ_TYPE_VOID) {
        jz_type_put(writer, " -> ");
        jz_type_write(writer, type->function.result);
      }
      break;
    case JZ_TYPE_STRUCT:
      jz_type_put(writer, type->struct_info->name.text);
      break;
    case JZ_TYPE_ENUM:
      jz_type_put(writer, type->enum_info->name.text);
      for (size_t i = 0; i < type->enum_args.count; ++i) {
        jz_type_put(writer, i > 0 ? ", " : "<");
        jz_type_write(writer, type->enum_args.items[i]);
      }
      if (type->enum_args.count > 0) {
        jz_type_put(writer, ">");
      }
      break;
    case JZ_TYPE_PARAM:
      jz_type_put(writer, type->param.text);
      break;
    case JZ_TYPE_UNKNOWN:
      jz_type_put(writer, "_");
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

static bool
jz_host_type_accept(const char** text, const char* wanted)
{
  size_t length = strlen(wanted);
  *text += strspn(*text, " ");
  if (strncmp(*text, wanted, length) != 0) {
    return false;
  }

  *text += length;
  return true;
}

static bool
jz_host_type_name(const char** text, const jz_type* type)
{
  static const char letters[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.";
  *text += strspn(*text, " ");
  const char* name = *text;
  size_t length = strspn(name, letters);
  *text += length;
  if (length == 0) {
    return false;
  }
  if (!type || (length == 1 && *name == '_')) {
    return true;
  }

  /* All other types have punctuation, so they can't be equal */
  char buffer[512];
  const char* wanted = type->kind == JZ_TYPE_ENUM
                       ? type->enum_info->name.text
                       : jz_type_format(type, buffer, sizeof(buffer));
  return strlen(wanted) == length && memcmp(wanted, name, length) == 0;
}

/* Moves the text to the end of the type. NULL fits every type */
static bool
jz_host_type_fits(const char** text, const jz_type* type, bool from_host)
{
  if (jz_host_type_accept(text, "?")) {
    if (type && type->kind == JZ_TYPE_OPTIONAL) {
      type = type->element;
    } else if (type && type->kind == JZ_TYPE_NULL) {
      type = NULL;
    } else if (type && from_host) {
      return false;
    }
    return jz_host_type_fits(text, type, from_host);
  }

  if (type && type->kind == JZ_TYPE_OPTIONAL && from_host) {
    type = type->element;
  }
  jz_type_kind kind = type ? type->kind : JZ_TYPE_ERROR;

  if (jz_host_type_accept(text, "[")) {
    bool is_array = kind == JZ_TYPE_ARRAY || kind == JZ_TYPE_EMPTY_ARRAY;
    bool is_dict = kind == JZ_TYPE_DICT || kind == JZ_TYPE_EMPTY_DICT;
    const jz_type* first = kind == JZ_TYPE_ARRAY ? type->element
                         : kind == JZ_TYPE_DICT  ? type->dict.key
                                                 : NULL;
    if ((type && !is_array && !is_dict)
        || !jz_host_type_fits(text, first, from_host)) {
      return false;
    }
    if (!jz_host_type_accept(text, ":")) {
      return !is_dict && jz_host_type_accept(text, "]");
    }
    const jz_type* value = kind == JZ_TYPE_DICT ? type->dict.value : NULL;
    return !is_array && jz_host_type_fits(text, value, from_host)
        && jz_host_type_accept(text, "]");
  }

  if (jz_host_type_accept(text, "(")) {
    if (type && kind != JZ_TYPE_FUNCTION) {
      return false;
    }

    /* The arguments go the other way */
    size_t count = 0;
    if (!jz_host_type_accept(text, ")")) {
      do {
        if (type && count == type->function.params.count) {
          return false;
        }
        const jz_type* param = type ? type->function.params.items[count] : NULL;
        if (!jz_host_type_fits(text, param, !from_host)) {
          return false;
        }
        ++count;
      } while (jz_host_type_accept(text, ","));
      if (!jz_host_type_accept(text, ")")) {
        return false;
      }
    }
    if (type && count != type->function.params.count) {
      return false;
    }

    const jz_type* result = type ? type->function.result : NULL;
    return jz_host_type_accept(text, "->")
           ? jz_host_type_fits(text, result, from_host)
           : !result || result->kind == JZ_TYPE_VOID;
  }

  if (!jz_host_type_name(text, type)) {
    return false;
  }

  /* The host can leave out the types of an enum, like in `Result` */
  if (!jz_host_type_accept(text, "<")) {
    return true;
  }
  jz_type_list args = kind == JZ_TYPE_ENUM ? type->enum_args
                                           : (jz_type_list){0};
  size_t count = 0;
  do {
    if (type && count == args.count) {
      return false;
    }
    if (!jz_host_type_fits(text, type ? args.items[count] : NULL, from_host)) {
      return false;
    }
    ++count;
  } while (jz_host_type_accept(text, ","));
  return (!type || count == args.count) && jz_host_type_accept(text, ">");
}

bool
jz_type_fits_host(const jz_type* type, const char* host, bool from_host)
{
  return jz_host_type_fits(&host, type, from_host)
      && host[strspn(host, " ")] == 0;
}
