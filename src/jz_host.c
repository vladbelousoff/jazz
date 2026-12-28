#include "jz.h"

#include "jz_bytecode.h"
#include "jz_types.h"
#include "jz_value.h"
#include "jz_vm.h"

#include <string.h>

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
jz_host_find_struct(const jz_vm* vm, const char* name, bool external)
{
  const jz_program* program = jz_vm_program(vm);
  for (size_t i = 0; program && i < program->struct_count; ++i) {
    const jz_struct_info* info = program->structs[i];
    if (info->external == external && strcmp(info->name, name) == 0) {
      return info;
    }
  }

  return NULL;
}

bool
jz_new_struct(jz_vm* vm, const char* name, jz_value* out)
{
  const jz_struct_info* info = jz_host_find_struct(vm, name, false);
  return info && jz_struct_new(info, out);
}

bool
jz_new_handle(jz_vm* vm,
              const char* name,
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

static bool
jz_host_find_field(jz_value value, const char* name, size_t* out)
{
  if (value.tag != JZ_TAG_STRUCT) {
    return false;
  }

  const jz_instance* instance = jz_value_instance(value);
  if (!instance) {
    return false;
  }

  const jz_struct_info* info = instance->info;
  for (size_t i = 0; i < info->field_count; ++i) {
    if (strcmp(info->field_names[i], name) == 0) {
      *out = i;
      return true;
    }
  }

  return false;
}

bool
jz_struct_set(jz_value* target, const char* field, jz_value value)
{
  size_t i;
  if (!jz_host_find_field(*target, field, &i)
      || !jz_value_fits(value, jz_value_instance(*target)->info->field_types[i])
      || !jz_struct_make_unique(target)) {
    jz_value_clear(&value);
    return false;
  }

  jz_value* slot = &jz_value_struct(*target)->fields[i];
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
jz_get_handle(jz_value value, const char* name, void** out)
{
  if (value.tag != JZ_TAG_STRUCT) {
    return false;
  }

  const jz_external_object* external = jz_value_external(value);
  if (!external || !external->base.info->external
      || strcmp(external->base.info->name, name) != 0) {
    return false;
  }

  *out = external->pointer;
  return true;
}

bool
jz_get_field(jz_value value, const char* field, jz_value* out)
{
  size_t i;
  if (!jz_host_find_field(value, field, &i)
      || jz_value_struct(value)->fields[i].tag == JZ_TAG_UNSET) {
    return false;
  }

  *out = jz_value_struct(value)->fields[i];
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
