#include "jz_value_json.h"

#include <stdlib.h>
#include <yyjson.h>

#include "jz_arena.h"
#include "jz_bytecode.h"
#include "jz_log.h"
#include "jz_utf8.h"

/* A container that was added to the document, but is still empty */
typedef struct jz_json_pending
{
  struct jz_json_pending* next;
  jz_value value;
  yyjson_mut_val* container;
} jz_json_pending;

/*
 * Values can nest deeply, so containers are queued instead of recursing.
 * Strings are referenced rather than copied, so the document must not
 * outlive the value and the program.
 */
typedef struct
{
  yyjson_mut_doc* doc;
  jz_arena arena;
  jz_json_pending* pending;
} jz_json_builder;

static yyjson_mut_val*
jz_json_container(jz_json_builder* builder,
                  jz_value value,
                  yyjson_mut_val* container)
{
  jz_json_pending* pending = jz_arena_alloc(&builder->arena, sizeof(*pending));
  if (!pending || !container) {
    return NULL;
  }

  *pending = (jz_json_pending){
    .next = builder->pending,
    .value = value,
    .container = container,
  };
  builder->pending = pending;
  return container;
}

static yyjson_mut_val*
jz_json_label(yyjson_mut_doc* doc, const char* prefix, const char* name)
{
  char text[256];
  jz_utf8_format(text, sizeof(text), "<%s%s>", prefix, name);
  return yyjson_mut_strcpy(doc, text);
}

static yyjson_mut_val*
jz_json_value(jz_json_builder* builder, jz_value value)
{
  yyjson_mut_doc* doc = builder->doc;
  switch (value.tag) {
    case JZ_TAG_BOOL:
      return yyjson_mut_bool(doc, value.boolean);
    case JZ_TAG_INT:
      return yyjson_mut_sint(doc, value.i32);
    case JZ_TAG_FLOAT:
      return yyjson_mut_float(doc, value.f32);
    case JZ_TAG_ENUM:
      return yyjson_mut_str(doc, jz_value_enum(value)->name.text);
    case JZ_TAG_FUNCTION:
    case JZ_TAG_CLOSURE:
      return jz_json_label(doc, "function ", jz_value_function(value)->name);
    case JZ_TAG_STRING: {
      const jz_string_object* string = jz_value_string(value);
      return yyjson_mut_strn(doc, string->data, string->length);
    }
    case JZ_TAG_ARRAY:
      return jz_json_container(builder, value, yyjson_mut_arr(doc));
    case JZ_TAG_STRUCT: {
      const jz_struct_info* info = jz_value_instance(value)->info;
      if (info->external) {
        return jz_json_label(doc, "", info->name.text);
      }
      return jz_json_container(builder, value, yyjson_mut_obj(doc));
    }
    case JZ_TAG_DICT:
      return jz_json_container(builder, value, yyjson_mut_obj(doc));
    case JZ_TAG_VARIANT: {
      yyjson_mut_val* outer = yyjson_mut_obj(doc);
      yyjson_mut_val* key =
        yyjson_mut_str(doc, jz_value_enum(value)->name.text);
      yyjson_mut_val* values =
        jz_json_container(builder, value, yyjson_mut_obj(doc));
      return yyjson_mut_obj_add(outer, key, values) ? outer : NULL;
    }
    default:
      return yyjson_mut_null(doc);
  }
}

/* JSON only has string keys, so the others are spelled out */
static yyjson_mut_val*
jz_json_key(jz_json_builder* builder, jz_value key)
{
  switch (key.tag) {
    case JZ_TAG_BOOL:
      return yyjson_mut_str(builder->doc, key.boolean ? "true" : "false");
    case JZ_TAG_INT: {
      char text[16];
      snprintf(text, sizeof(text), "%d", key.i32);
      return yyjson_mut_strcpy(builder->doc, text);
    }
    default:
      return jz_json_value(builder, key);
  }
}

static bool
jz_json_fill_array(jz_json_builder* builder,
                   yyjson_mut_val* container,
                   const jz_array_object* array)
{
  for (size_t i = 0; i < array->count; ++i) {
    yyjson_mut_val* item = jz_json_value(builder, array->items[i]);
    if (!yyjson_mut_arr_add_val(container, item)) {
      return false;
    }
  }

  return true;
}

static bool
jz_json_fill_dict(jz_json_builder* builder,
                  yyjson_mut_val* container,
                  const jz_dict_object* dict)
{
  for (size_t i = 0; i < dict->count; ++i) {
    yyjson_mut_val* key = jz_json_key(builder, dict->entries[i].key);
    yyjson_mut_val* value = jz_json_value(builder, dict->entries[i].value);
    if (!yyjson_mut_obj_add(container, key, value)) {
      return false;
    }
  }

  return true;
}

static bool
jz_json_fill_fields(jz_json_builder* builder,
                    yyjson_mut_val* container,
                    const jz_name* names,
                    const jz_value* fields,
                    size_t count)
{
  for (size_t i = 0; i < count; ++i) {
    yyjson_mut_val* key = yyjson_mut_str(builder->doc, names[i].text);
    yyjson_mut_val* value = jz_json_value(builder, fields[i]);
    if (!yyjson_mut_obj_add(container, key, value)) {
      return false;
    }
  }

  return true;
}

static bool
jz_json_fill(jz_json_builder* builder, const jz_json_pending* pending)
{
  jz_value value = pending->value;
  switch (value.tag) {
    case JZ_TAG_ARRAY:
      return jz_json_fill_array(builder, pending->container,
                                jz_value_array(value));
    case JZ_TAG_DICT:
      return jz_json_fill_dict(builder, pending->container,
                               jz_value_dict(value));
    case JZ_TAG_VARIANT: {
      const jz_enum_member* member = jz_value_enum(value);
      return jz_json_fill_fields(builder, pending->container,
                                 member->value_names,
                                 jz_value_variant(value)->values,
                                 member->value_count);
    }
    default: {
      const jz_struct_info* info = jz_value_instance(value)->info;
      return jz_json_fill_fields(builder, pending->container,
                                 info->field_names,
                                 jz_value_struct(value)->fields,
                                 info->field_count);
    }
  }
}

static bool
jz_json_build(jz_json_builder* builder, jz_value value)
{
  yyjson_mut_val* root = jz_json_value(builder, value);
  if (!root) {
    return false;
  }

  while (builder->pending) {
    const jz_json_pending* pending = builder->pending;
    builder->pending = pending->next;
    if (!jz_json_fill(builder, pending)) {
      return false;
    }
  }

  yyjson_mut_doc_set_root(builder->doc, root);
  return true;
}

/* The host should only create UTF-8 strings, but nothing checks that */
#define JZ_JSON_FLAGS                                                     \
  (YYJSON_WRITE_INF_AND_NAN_AS_NULL | YYJSON_WRITE_ALLOW_INVALID_UNICODE)

static yyjson_mut_doc*
jz_json_document(jz_value value)
{
  jz_json_builder builder = {.doc = yyjson_mut_doc_new(NULL)};
  bool ok = builder.doc && jz_json_build(&builder, value);
  jz_arena_free(&builder.arena);
  if (!ok) {
    jz_log(JZ_LOG_ERR, "Out of memory while building JSON");
    yyjson_mut_doc_free(builder.doc);
    return NULL;
  }

  return builder.doc;
}

bool
jz_value_json_string(jz_value value, jz_json_style style, jz_value* out)
{
  yyjson_mut_doc* doc = jz_json_document(value);
  if (!doc) {
    return false;
  }

  yyjson_write_flag flags = JZ_JSON_FLAGS;
  if (style == JZ_JSON_TWO_SPACES) {
    flags |= YYJSON_WRITE_PRETTY_TWO_SPACES;
  } else if (style == JZ_JSON_FOUR_SPACES) {
    flags |= YYJSON_WRITE_PRETTY;
  }

  size_t length;
  yyjson_write_err error;
  char* text = yyjson_mut_write_opts(doc, flags, NULL, &length, &error);
  yyjson_mut_doc_free(doc);
  if (!text) {
    jz_log(JZ_LOG_ERR, "Failed to write JSON: %s", error.msg);
    return false;
  }

  /* yyjson allocated the text, so jz_free doesn't know it */
  bool ok = jz_new_string(text, length, out);
  free(text);
  return ok;
}
