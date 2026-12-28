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

static const jz_struct_info*
jz_host_find_struct(const jz_vm* vm, jz_id name, bool external)
{
  const jz_program* program = jz_vm_program(vm);
  for (size_t i = 0; program && i < program->struct_count; ++i) {
    const jz_struct_info* info = program->structs[i];
    if (info->external == external && info->name.id == name) {
      return info;
    }
  }

  return NULL;
}

bool
jz_new_struct(jz_vm* vm, jz_id name, jz_value* out)
{
  const jz_struct_info* info = jz_host_find_struct(vm, name, false);
  return info && jz_struct_new(info, out);
}

static const jz_enum_info*
jz_host_find_enum(const jz_vm* vm, jz_id name)
{
  const jz_program* program = jz_vm_program(vm);
  const jz_type* type = program ? program->types.types : NULL;
  for (; type; type = type->next) {
    if (type->kind == JZ_TYPE_ENUM && type->enum_info->name.id == name) {
      return type->enum_info;
    }
  }

  return NULL;
}

bool
jz_new_enum(jz_vm* vm, jz_id name, jz_id member, jz_value* out)
{
  const jz_enum_info* info = jz_host_find_enum(vm, name);
  for (size_t i = 0; info && i < info->member_count; ++i) {
    const jz_enum_member* found = &info->members[i];
    if (found->name.id != member) {
      continue;
    }
    if (found->value_count > 0) {
      return jz_variant_new(found, out);
    }
    *out = jz_value_from_pointer(JZ_TAG_ENUM, found);
    return true;
  }

  return false;
}

bool
jz_new_handle(jz_vm* vm,
              jz_id name,
              void* pointer,
              void (*release)(void* pointer),
              jz_value* out)
{
  const jz_struct_info* info = jz_host_find_struct(vm, name, true);
  return info && jz_external_new(info, pointer, release, out);
}

bool
jz_array_push(jz_value* array, jz_value value)
{
  bool is_gone = value.tag == JZ_TAG_STRUCT && !jz_value_instance(value);
  if (array->tag != JZ_TAG_ARRAY || is_gone
      || !jz_array_append(array, value)) {
    jz_value_clear(&value);
    return false;
  }

  return true;
}

/* Returns NULL when there is no such field. The type can be NULL */
static jz_value*
jz_host_find_field(jz_value value, jz_id name, const jz_type** type)
{
  size_t count;
  const jz_name* names;
  const jz_type* const* types;
  jz_value* fields;
  if (value.tag == JZ_TAG_STRUCT) {
    jz_instance* instance = jz_value_instance(value);
    if (!instance || instance->info->external) {
      return NULL;
    }
    count = instance->info->field_count;
    names = instance->info->field_names;
    types = instance->info->field_types;
    fields = ((jz_struct_object*)instance)->fields;
  } else if (value.tag == JZ_TAG_VARIANT) {
    const jz_enum_member* member = jz_value_enum(value);
    count = member->value_count;
    names = member->value_names;
    types = member->value_types;
    fields = jz_value_variant(value)->values;
  } else {
    return NULL;
  }

  for (size_t i = 0; i < count; ++i) {
    if (names[i].id == name) {
      if (type) {
        *type = types[i];
      }
      return &fields[i];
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

bool
jz_is_null(jz_value value)
{
  return value.tag == JZ_TAG_NULL;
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

bool
jz_get_handle(jz_value value, jz_id name, void** out)
{
  if (value.tag != JZ_TAG_STRUCT) {
    return false;
  }

  const jz_external_object* external = jz_value_external(value);
  if (!external || !external->base.info->external
      || external->base.info->name.id != name) {
    return false;
  }

  *out = external->pointer;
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
jz_get_member_name(jz_value value, const char** out)
{
  if (value.tag != JZ_TAG_ENUM && value.tag != JZ_TAG_VARIANT) {
    return false;
  }

  *out = jz_value_enum(value)->name.text;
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
jz_get_length(jz_value array, size_t* out)
{
  if (array.tag != JZ_TAG_ARRAY) {
    return false;
  }

  *out = jz_value_array(array)->count;
  return true;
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
