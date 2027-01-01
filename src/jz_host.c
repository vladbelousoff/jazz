#include "jz.h"

#include "jz_bytecode.h"
#include "jz_types.h"
#include "jz_value.h"
#include "jz_vm.h"

jz_value
jz_null(void)
{
  return (jz_value){.tag = JZ_TAG_NULL};
}

jz_value
jz_bool(bool value)
{
  return (jz_value){.tag = JZ_TAG_BOOL, .boolean = value};
}

jz_value
jz_int(int32_t value)
{
  return (jz_value){.tag = JZ_TAG_INT, .i32 = value};
}

jz_value
jz_float(float value)
{
  return (jz_value){.tag = JZ_TAG_FLOAT, .f32 = value};
}

bool
jz_new_array(jz_value* out)
{
  return jz_array_new(0, out);
}

bool
jz_new_dict(jz_value* out)
{
  return jz_dict_new(out);
}

static const jz_struct_info*
jz_host_find_struct(const jz_script* script, jz_id name, bool external)
{
  const jz_program* program = &script->program;
  for (size_t i = 0; i < program->struct_count; ++i) {
    const jz_struct_info* info = program->structs[i];
    bool is_external = info->kind == JZ_STRUCT_EXTERNAL;
    if (is_external == external && info->name.id == name) {
      return info;
    }
  }

  return NULL;
}

bool
jz_new_struct(jz_script* script, jz_id name, jz_value* out)
{
  const jz_struct_info* info = jz_host_find_struct(script, name, false);
  return info && jz_struct_new(info, out);
}

static const jz_enum_info*
jz_host_find_enum(const jz_script* script, jz_id name)
{
  const jz_program* program = &script->program;
  for (size_t i = 0; i < program->enum_count; ++i) {
    if (program->enums[i]->name.id == name) {
      return program->enums[i];
    }
  }

  return NULL;
}

bool
jz_script_has_type(const jz_script* script, jz_id name)
{
  return jz_host_find_struct(script, name, false)
      || jz_host_find_struct(script, name, true)
      || jz_host_find_enum(script, name);
}

bool
jz_new_enum(jz_script* script, jz_id name, jz_id member, jz_value* out)
{
  const jz_enum_info* info = jz_host_find_enum(script, name);
  for (size_t i = 0; info && i < info->member_count; ++i) {
    const jz_enum_member* found = &info->members[i];
    if (found->name.id != member) {
      continue;
    }
    if (found->values.count > 0) {
      return jz_variant_new(found, out);
    }
    *out = jz_value_from_pointer(JZ_TAG_ENUM, found);
    return true;
  }

  return false;
}

bool
jz_new_handle(jz_script* script,
              jz_id name,
              void* pointer,
              void (*release)(void* pointer),
              jz_value* out)
{
  const jz_struct_info* info = jz_host_find_struct(script, name, true);
  return info && jz_external_new(info, pointer, NULL, release, out);
}

bool
jz_new_shared_handle(jz_script* script,
                     jz_id name,
                     void* pointer,
                     void* owner,
                     void (*release)(void* owner),
                     jz_value* out)
{
  const jz_struct_info* info = jz_host_find_struct(script, name, true);
  return info && owner && jz_external_new(info, pointer, owner, release, out);
}

static bool
jz_host_is_gone(jz_value value)
{
  return value.tag == JZ_TAG_STRUCT && !jz_value_instance(value);
}

bool
jz_array_push(jz_value* array, jz_value value)
{
  if (array->tag != JZ_TAG_ARRAY || jz_host_is_gone(value)
      || !jz_array_append(array, value)) {
    jz_value_clear(&value);
    return false;
  }

  return true;
}

/* Keys are compared without looking at their tags, so all need the same one */
static bool
jz_host_fits_key(const jz_dict_object* dict, jz_value key)
{
  if (dict->count > 0) {
    return key.tag == dict->entries[0].key.tag;
  }

  return key.tag == JZ_TAG_BOOL || key.tag == JZ_TAG_INT
      || key.tag == JZ_TAG_ENUM || key.tag == JZ_TAG_STRING;
}

bool
jz_dict_put(jz_value* dict, jz_value key, jz_value value)
{
  if (dict->tag != JZ_TAG_DICT || !jz_host_fits_key(jz_value_dict(*dict), key)
      || jz_host_is_gone(value) || !jz_dict_set(dict, key, value)) {
    jz_value_clear(&key);
    jz_value_clear(&value);
    return false;
  }

  return true;
}

/* Sets no fields when the value has none. Returns where their values are */
static jz_value*
jz_host_fields(jz_value value, jz_field_list* fields)
{
  *fields = (jz_field_list){0};
  if (value.tag == JZ_TAG_STRUCT) {
    jz_instance* instance = jz_value_instance(value);
    if (instance && instance->info->kind != JZ_STRUCT_EXTERNAL) {
      *fields = instance->info->fields;
      return ((jz_struct_object*)instance)->fields;
    }
  } else if (value.tag == JZ_TAG_VARIANT) {
    *fields = jz_value_enum(value)->values;
    return jz_value_variant(value)->values;
  }

  return NULL;
}

/* Returns NULL when there is no such field. The type can be NULL */
static jz_value*
jz_host_find_field(jz_value value, jz_id name, const jz_type** type)
{
  jz_field_list fields;
  jz_value* values = jz_host_fields(value, &fields);
  for (size_t i = 0; i < fields.count; ++i) {
    if (fields.items[i].name.id == name) {
      if (type) {
        *type = fields.items[i].type;
      }
      return &values[i];
    }
  }

  return NULL;
}

static bool
jz_host_make_unique(jz_value* value)
{
  return value->tag == JZ_TAG_STRUCT ? jz_struct_make_unique(value)
                                     : jz_variant_make_unique(value);
}

bool
jz_set_field(jz_value* target, jz_id field, jz_value value)
{
  const jz_type* type;
  if (!jz_host_find_field(*target, field, &type)
      || !jz_value_fits(value, type) || !jz_host_make_unique(target)) {
    jz_value_clear(&value);
    return false;
  }

  jz_value* slot = jz_host_find_field(*target, field, NULL);
  jz_value_clear(slot);
  *slot = value;
  return true;
}

jz_kind
jz_get_kind(jz_value value)
{
  switch (value.tag) {
    case JZ_TAG_NULL:
      return JZ_KIND_NULL;
    case JZ_TAG_BOOL:
      return JZ_KIND_BOOL;
    case JZ_TAG_INT:
      return JZ_KIND_INT;
    case JZ_TAG_FLOAT:
      return JZ_KIND_FLOAT;
    case JZ_TAG_STRING:
      return JZ_KIND_STRING;
    case JZ_TAG_ARRAY:
      return JZ_KIND_ARRAY;
    case JZ_TAG_DICT:
      return JZ_KIND_DICT;
    case JZ_TAG_ENUM:
    case JZ_TAG_VARIANT:
      return JZ_KIND_ENUM;
    case JZ_TAG_FUNCTION:
    case JZ_TAG_CLOSURE:
      return JZ_KIND_FUNCTION;
    case JZ_TAG_STRUCT: {
      const jz_instance* instance = jz_value_instance(value);
      if (!instance) {
        return JZ_KIND_NONE;
      }
      return instance->info->kind == JZ_STRUCT_EXTERNAL ? JZ_KIND_HANDLE
                                                        : JZ_KIND_STRUCT;
    }
    default:
      return JZ_KIND_NONE;
  }
}

bool
jz_is_null(jz_value value)
{
  return value.tag == JZ_TAG_NULL;
}

bool
jz_get_type(jz_value value, jz_name* out)
{
  if (value.tag == JZ_TAG_ENUM || value.tag == JZ_TAG_VARIANT) {
    *out = jz_value_enum(value)->info->name;
    return true;
  }
  if (value.tag == JZ_TAG_STRUCT && jz_value_instance(value)) {
    *out = jz_value_instance(value)->info->name;
    return true;
  }

  return false;
}

bool
jz_get_bool(jz_value value, bool* out)
{
  if (value.tag != JZ_TAG_BOOL) {
    return false;
  }

  *out = value.boolean;
  return true;
}

bool
jz_get_int(jz_value value, int32_t* out)
{
  if (value.tag != JZ_TAG_INT) {
    return false;
  }

  *out = value.i32;
  return true;
}

bool
jz_get_float(jz_value value, float* out)
{
  if (value.tag != JZ_TAG_FLOAT) {
    return false;
  }

  *out = value.f32;
  return true;
}

bool
jz_get_string(jz_value value, const char** text, size_t* length)
{
  if (value.tag != JZ_TAG_STRING) {
    return false;
  }

  const jz_string_object* string = jz_value_string(value);
  *text = string->data;
  if (length) {
    *length = string->length;
  }
  return true;
}

/* Returns NULL when the value is something else */
static const jz_external_object*
jz_host_find_handle(jz_value value, jz_id name)
{
  if (value.tag != JZ_TAG_STRUCT) {
    return NULL;
  }

  const jz_external_object* external = jz_value_external(value);
  if (!external || external->base.info->kind != JZ_STRUCT_EXTERNAL
      || external->base.info->name.id != name) {
    return NULL;
  }

  return external;
}

bool
jz_get_handle(jz_value value, jz_id name, void** out)
{
  const jz_external_object* external = jz_host_find_handle(value, name);
  if (!external) {
    return false;
  }

  *out = external->pointer;
  return true;
}

bool
jz_get_handle_owner(jz_value value, jz_id name, void** out)
{
  const jz_external_object* external = jz_host_find_handle(value, name);
  if (!external || !external->owner) {
    return false;
  }

  *out = external->owner;
  return true;
}

bool
jz_get_enum(jz_value value, jz_id name, jz_id* member)
{
  if ((value.tag != JZ_TAG_ENUM && value.tag != JZ_TAG_VARIANT)
      || jz_value_enum(value)->info->name.id != name) {
    return false;
  }

  *member = jz_value_enum(value)->name.id;
  return true;
}

bool
jz_get_member(jz_value value, jz_name* out)
{
  if (value.tag != JZ_TAG_ENUM && value.tag != JZ_TAG_VARIANT) {
    return false;
  }

  *out = jz_value_enum(value)->name;
  return true;
}

bool
jz_get_field(jz_value value, jz_id field, jz_value* out)
{
  const jz_value* found = jz_host_find_field(value, field, NULL);
  if (!found || found->tag == JZ_TAG_UNSET) {
    return false;
  }

  *out = *found;
  return true;
}

bool
jz_get_field_at(jz_value value, size_t index, jz_name* name, jz_value* out)
{
  jz_field_list fields;
  const jz_value* values = jz_host_fields(value, &fields);
  if (index >= fields.count || values[index].tag == JZ_TAG_UNSET) {
    return false;
  }

  *name = fields.items[index].name;
  *out = values[index];
  return true;
}

bool
jz_get_count(jz_value value, size_t* out)
{
  if (value.tag == JZ_TAG_ARRAY) {
    *out = jz_value_array(value)->count;
    return true;
  }
  if (value.tag == JZ_TAG_DICT) {
    *out = jz_value_dict(value)->count;
    return true;
  }

  return false;
}

bool
jz_get_item(jz_value array, size_t index, jz_value* out)
{
  if (array.tag != JZ_TAG_ARRAY || index >= jz_value_array(array)->count) {
    return false;
  }

  *out = jz_value_array(array)->items[index];
  return true;
}

bool
jz_get_entry(jz_value dict, jz_value key, jz_value* out)
{
  if (dict.tag != JZ_TAG_DICT || !jz_host_fits_key(jz_value_dict(dict), key)) {
    return false;
  }

  const jz_value* found = jz_dict_get(dict, key);
  if (!found) {
    return false;
  }

  *out = *found;
  return true;
}

bool
jz_get_entry_at(jz_value dict, size_t index, jz_value* key, jz_value* out)
{
  if (dict.tag != JZ_TAG_DICT || index >= jz_value_dict(dict)->count) {
    return false;
  }

  const jz_dict_entry* entry = &jz_value_dict(dict)->entries[index];
  *key = entry->key;
  *out = entry->value;
  return true;
}

jz_value
jz_retain(jz_value value)
{
  return jz_value_copy(value);
}

void
jz_release(jz_value value)
{
  jz_value_clear(&value);
}
