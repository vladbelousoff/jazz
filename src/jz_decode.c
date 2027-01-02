#include "jz_decode.h"

#include "jz_bytecode.h"
#include "jz_types.h"
#include "jz_utf8.h"
#include "jz_value.h"
#include "jz_vm.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <yyjson.h>

/* Reading calls itself for each level */
#define JZ_DECODE_MAX_DEPTH 500

/* Where a value is in the JSON, like `players[2].name` */
typedef struct jz_decode_path
{
  const struct jz_decode_path* outer; /* NULL for the whole value */
  const char* name;                   /* NULL for an item of an array */
  size_t index;
  size_t depth;
} jz_decode_path;

/* Without a message, a failure isn't the fault of the JSON */
typedef struct
{
  jz_script* script;
  char message[512];
} jz_decoder;

static const char*
jz_decode_path_text(const jz_decode_path* path, char* text, size_t size)
{
  if (!path->outer) {
    return "The value";
  }

  /* Starts with the last part, which says the most if there is no room */
  size_t start = size - 2;
  memcpy(text + start, "`", 2);
  for (; path->outer; path = path->outer) {
    char index[24];
    snprintf(index, sizeof(index), "[%zu]", path->index);
    const char* part = path->name ? path->name : index;
    size_t length = strlen(part);
    bool has_dot = path->name && path->outer->outer;
    if (length + has_dot + 4 > start) {
      start -= 3;
      memcpy(text + start, "...", 3);
      break;
    }
    start -= length;
    memcpy(text + start, part, length);
    if (has_dot) {
      text[--start] = '.';
    }
  }

  text[--start] = '`';
  return text + start;
}

static bool
jz_decode_fail(jz_decoder* decoder,
               const jz_decode_path* path,
               const char* fmt,
               ...)
{
  char where[200];
  size_t length =
    jz_utf8_format(decoder->message, sizeof(decoder->message), "%s ",
                   jz_decode_path_text(path, where, sizeof(where)));
  va_list ap;
  va_start(ap, fmt);
  jz_utf8_format_args(decoder->message + length,
                      sizeof(decoder->message) - length, fmt, ap);
  va_end(ap);
  return false;
}

static bool
jz_decode_mismatch(jz_decoder* decoder,
                   const jz_decode_path* path,
                   yyjson_val* json,
                   const jz_type* type)
{
  char number[32];
  const char* found = "an object";
  switch (yyjson_get_type(json)) {
    case YYJSON_TYPE_NULL:
      found = "null";
      break;
    case YYJSON_TYPE_BOOL:
      found = yyjson_get_bool(json) ? "true" : "false";
      break;
    case YYJSON_TYPE_NUM:
      snprintf(number, sizeof(number), "%.10g", yyjson_get_num(json));
      found = number;
      break;
    case YYJSON_TYPE_STR:
      found = "a string";
      break;
    case YYJSON_TYPE_ARR:
      found = "an array";
      break;
    default:
      break;
  }

  char expected[128];
  return jz_decode_fail(decoder, path, "must be %s, not %s",
                        jz_type_format(type, expected, sizeof(expected)),
                        found);
}

static bool
jz_decode_value(jz_decoder* decoder,
                yyjson_val* json,
                const jz_type* type,
                const jz_type_scope* scope,
                const jz_decode_path* path,
                jz_value* out);

static bool
jz_decode_int(yyjson_val* json, int32_t* out)
{
  if (yyjson_is_uint(json)) {
    uint64_t value = yyjson_get_uint(json);
    *out = value <= INT32_MAX ? (int32_t)value : 0;
    return value <= INT32_MAX;
  }

  int64_t value = yyjson_is_sint(json) ? yyjson_get_sint(json) : INT64_MIN;
  *out = value >= INT32_MIN ? (int32_t)value : 0;
  return value >= INT32_MIN;
}

static bool
jz_decode_string(jz_decoder* decoder,
                 yyjson_val* json,
                 const jz_decode_path* path,
                 jz_value* out)
{
  const char* text = yyjson_get_str(json);
  size_t length = yyjson_get_len(json);
  return strlen(text) == length
         ? jz_new_string(text, length, out)
         : jz_decode_fail(decoder, path, "has the character \\u0000");
}

static bool
jz_decode_array(jz_decoder* decoder,
                yyjson_val* json,
                const jz_type* type,
                const jz_type_scope* scope,
                const jz_decode_path* path,
                jz_value* out)
{
  jz_value array;
  if (!jz_array_new(yyjson_arr_size(json), &array)) {
    return false;
  }

  size_t i;
  size_t count;
  yyjson_val* item;
  yyjson_arr_foreach(json, i, count, item) {
    const jz_decode_path inner = {path, NULL, i, path->depth + 1};
    jz_value value;
    if (!jz_decode_value(decoder, item, type->element, scope, &inner,
                         &value)) {
      jz_value_clear(&array);
      return false;
    }
    jz_array_append(&array, value); /* It has room */
  }

  *out = array;
  return true;
}

static const jz_enum_member*
jz_decode_member(const jz_enum_info* info, const char* name)
{
  for (size_t i = 0; i < info->member_count; ++i) {
    if (strcmp(info->members[i].name.text, name) == 0) {
      return &info->members[i];
    }
  }

  return NULL;
}

/* All keys are strings in JSON */
static bool
jz_decode_key(jz_decoder* decoder,
              yyjson_val* json,
              const jz_type* type,
              const jz_decode_path* path,
              jz_value* out)
{
  const char* text = yyjson_get_str(json);
  switch (type->kind) {
    case JZ_TYPE_STRING:
      return jz_decode_string(decoder, json, path, out);
    case JZ_TYPE_INT: {
      int32_t value;
      if (jz_text_to_int(text, yyjson_get_len(json), &value)) {
        *out = jz_int(value);
        return true;
      }
      break;
    }
    case JZ_TYPE_BOOL: {
      bool value = strcmp(text, "true") == 0;
      if (value || strcmp(text, "false") == 0) {
        *out = jz_bool(value);
        return true;
      }
      break;
    }
    default: {
      const jz_enum_member* member = jz_decode_member(type->enum_info, text);
      if (member) {
        *out = jz_value_from_pointer(JZ_TAG_ENUM, member);
        return true;
      }
      break;
    }
  }

  char expected[128];
  return jz_decode_fail(decoder, path, "has the key `%s`, which isn't %s",
                        text, jz_type_format(type, expected, sizeof(expected)));
}

static bool
jz_decode_dict(jz_decoder* decoder,
               yyjson_val* json,
               const jz_type* type,
               const jz_type_scope* scope,
               const jz_decode_path* path,
               jz_value* out)
{
  jz_value dict;
  if (!jz_dict_new(&dict)) {
    return false;
  }

  size_t i;
  size_t count;
  yyjson_val* name;
  yyjson_val* item;
  yyjson_obj_foreach(json, i, count, name, item) {
    const jz_decode_path inner = {path, yyjson_get_str(name), 0,
                                  path->depth + 1};
    jz_value key;
    jz_value value = {.tag = JZ_TAG_NULL};
    if (!jz_decode_key(decoder, name, type->dict.key, path, &key)) {
      jz_value_clear(&dict);
      return false;
    }
    if (!jz_decode_value(decoder, item, type->dict.value, scope, &inner,
                         &value)
        || !jz_dict_set(&dict, key, value)) {
      jz_value_clear(&key);
      jz_value_clear(&value);
      jz_value_clear(&dict);
      return false;
    }
  }

  *out = dict;
  return true;
}

static bool
jz_decode_default(jz_decoder* decoder, const jz_field* field, jz_value* out)
{
  const jz_program* program = &decoder->script->program;
  const jz_function* function =
    &program->functions[field->default_function - 1];
  jz_callback callback;
  return jz_callback_init(&callback, decoder->script,
                          jz_value_from_pointer(JZ_TAG_FUNCTION, function))
      && jz_callback_call(&callback, out);
}

/* The values are unset, and stay like that after the first failure */
static bool
jz_decode_fields(jz_decoder* decoder,
                 yyjson_val* json,
                 jz_field_list fields,
                 const jz_type_scope* scope,
                 const jz_decode_path* path,
                 jz_value* values)
{
  for (size_t i = 0; i < fields.count; ++i) {
    const jz_field* field = &fields.items[i];
    const jz_decode_path inner = {path, field->name.text, 0, path->depth + 1};
    yyjson_val* item = yyjson_obj_get(json, field->name.text);
    jz_value value = {.tag = JZ_TAG_NULL};
    bool ok;
    if (item) {
      ok = jz_decode_value(decoder, item, field->type, scope, &inner, &value);
    } else if (field->default_function) {
      ok = jz_decode_default(decoder, field, &value);
    } else {
      const jz_type_scope* outer = scope;
      ok = jz_type_resolve(field->type, &outer)->kind == JZ_TYPE_OPTIONAL
        || jz_decode_fail(decoder, path, "has no `%s`", field->name.text);
    }
    if (!ok) {
      return false;
    }
    values[i] = value;
  }

  return true;
}

static bool
jz_decode_struct(jz_decoder* decoder,
                 yyjson_val* json,
                 const jz_type* type,
                 const jz_decode_path* path,
                 jz_value* out)
{
  jz_value value;
  if (!jz_struct_new(type->struct_info, &value)) {
    return false;
  }

  if (!jz_decode_fields(decoder, json, type->struct_info->fields, NULL, path,
                        jz_value_struct(value)->fields)) {
    jz_value_clear(&value);
    return false;
  }

  *out = value;
  return true;
}

/* `"Quit"`, or `{"Move": {"x": 1, "y": 2}}` for a member with values */
static bool
jz_decode_enum(jz_decoder* decoder,
               yyjson_val* json,
               const jz_type* type,
               const jz_type_scope* scope,
               const jz_decode_path* path,
               jz_value* out)
{
  yyjson_val* values = NULL;
  yyjson_val* name = json;
  if (yyjson_obj_size(json) == 1) {
    yyjson_obj_iter iter = yyjson_obj_iter_with(json);
    name = yyjson_obj_iter_next(&iter);
    values = yyjson_obj_iter_get_val(name);
  }
  if (!yyjson_is_str(name)) {
    return jz_decode_mismatch(decoder, path, json, type);
  }

  const char* text = yyjson_get_str(name);
  const jz_enum_member* member = jz_decode_member(type->enum_info, text);
  if (!member) {
    return jz_decode_fail(decoder, path, "must be %s, which has no member `%s`",
                          type->enum_info->name.text, text);
  }
  if (member->values.count == 0) {
    *out = jz_value_from_pointer(JZ_TAG_ENUM, member);
    return !values
        || jz_decode_fail(decoder, path, "has values, but `%s` has none",
                          text);
  }
  if (!yyjson_is_obj(values)) {
    return jz_decode_fail(decoder, path, "needs an object with the values of "
                          "`%s`", text);
  }

  jz_value value;
  if (!jz_variant_new(member, &value)) {
    return false;
  }

  const jz_decode_path inner = {path, member->name.text, 0, path->depth + 1};
  const jz_type_scope types = {type->enum_args, scope};
  if (!jz_decode_fields(decoder, values, member->values, &types, &inner,
                        jz_value_variant(value)->values)) {
    jz_value_clear(&value);
    return false;
  }

  *out = value;
  return true;
}

static bool
jz_decode_value(jz_decoder* decoder,
                yyjson_val* json,
                const jz_type* type,
                const jz_type_scope* scope,
                const jz_decode_path* path,
                jz_value* out)
{
  if (path->depth > JZ_DECODE_MAX_DEPTH) {
    return jz_decode_fail(decoder, path, "is nested too deeply");
  }

  type = jz_type_resolve(type, &scope);
  switch (type->kind) {
    case JZ_TYPE_NULL:
    case JZ_TYPE_OPTIONAL:
      if (yyjson_is_null(json)) {
        *out = jz_null();
        return true;
      }
      return type->kind == JZ_TYPE_OPTIONAL
             ? jz_decode_value(decoder, json, type->element, scope, path, out)
             : jz_decode_mismatch(decoder, path, json, type);
    case JZ_TYPE_BOOL:
      *out = jz_bool(yyjson_get_bool(json));
      return yyjson_is_bool(json)
          || jz_decode_mismatch(decoder, path, json, type);
    case JZ_TYPE_INT: {
      int32_t value;
      bool ok = jz_decode_int(json, &value);
      *out = jz_int(value);
      return ok || jz_decode_mismatch(decoder, path, json, type);
    }
    case JZ_TYPE_FLOAT: {
      float value = (float)yyjson_get_num(json);
      *out = jz_float(value);
      return (yyjson_is_num(json) && isfinite(value))
          || jz_decode_mismatch(decoder, path, json, type);
    }
    case JZ_TYPE_STRING:
      return yyjson_is_str(json)
             ? jz_decode_string(decoder, json, path, out)
             : jz_decode_mismatch(decoder, path, json, type);
    case JZ_TYPE_ARRAY:
      return yyjson_is_arr(json)
             ? jz_decode_array(decoder, json, type, scope, path, out)
             : jz_decode_mismatch(decoder, path, json, type);
    case JZ_TYPE_DICT:
      return yyjson_is_obj(json)
             ? jz_decode_dict(decoder, json, type, scope, path, out)
             : jz_decode_mismatch(decoder, path, json, type);
    case JZ_TYPE_ENUM:
      return jz_decode_enum(decoder, json, type, scope, path, out);
    case JZ_TYPE_STRUCT:
      if (type->struct_info->kind != JZ_STRUCT_EXTERNAL) {
        return yyjson_is_obj(json)
               ? jz_decode_struct(decoder, json, type, path, out)
               : jz_decode_mismatch(decoder, path, json, type);
      }
      break;
    default:
      break;
  }

  char text[128];
  jz_script_error(decoder->script, "`json.decode` can't make %s",
                  jz_type_format(type, text, sizeof(text)));
  return false;
}

static bool
jz_decode_result(jz_script* script,
                 const char* member,
                 const char* field,
                 jz_value value,
                 jz_value* result)
{
  if (!jz_new_enum(script, jz_id_of("result.Result"), jz_id_of(member),
                   result)) {
    jz_value_clear(&value);
    return false;
  }

  return jz_set_field(result, jz_id_of(field), value);
}

static bool
jz_decode_failed(jz_script* script, const char* message, jz_value* result)
{
  jz_value text;
  return jz_new_string(message, strlen(message), &text)
      && jz_decode_result(script, "Failed", "message", text, result);
}

bool
jz_json_decode(jz_script* script,
               const jz_value* args,
               size_t arg_count,
               jz_value* result,
               void* user)
{
  (void)user;
  const jz_type* type = jz_script_arg_type(script, 0);
  if (arg_count != 1 || args[0].tag != JZ_TAG_STRING || !type) {
    return false;
  }

  jz_decoder decoder = {.script = script};
  const jz_string_object* text = jz_value_string(args[0]);
  yyjson_read_err error;
  yyjson_doc* doc =
    yyjson_read_opts((char*)text->data, text->length, 0, NULL, &error);
  if (!doc) {
    size_t line = 1;
    size_t column = 1;
    size_t character;
    yyjson_locate_pos(text->data, text->length, error.pos, &line, &column,
                      &character);
    jz_utf8_format(decoder.message, sizeof(decoder.message),
                   "Invalid JSON at line %zu, column %zu: %s", line, column,
                   text->length > 0 ? error.msg : "unexpected end of data");
    return error.code != YYJSON_READ_ERROR_MEMORY_ALLOCATION
        && jz_decode_failed(script, decoder.message, result);
  }

  const jz_decode_path path = {0};
  jz_value value;
  bool ok = jz_decode_value(&decoder, yyjson_doc_get_root(doc), type, NULL,
                            &path, &value);
  yyjson_doc_free(doc);
  return ok ? jz_decode_result(script, "Ok", "value", value, result)
            : decoder.message[0]
                && jz_decode_failed(script, decoder.message, result);
}
