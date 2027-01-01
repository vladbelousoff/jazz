/*
 * For the library of a package. Include this in the file that has
 * jz_package_init, and in no other one, because it defines all functions of
 * jz.h. Other files of the library only need jz.h or jz.hpp.
 */
#pragma once

#include "jz_api.h"

#include <stdarg.h>
#include <stdio.h>

#if defined(_WIN32)
#define JZ_PACKAGE_EXPORT __declspec(dllexport)
#define JZ_PACKAGE_LOCAL
#else
#define JZ_PACKAGE_EXPORT __attribute__((visibility("default")))
#define JZ_PACKAGE_LOCAL __attribute__((visibility("hidden")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * You write this one. It runs for every script that needs the library, and
 * registers the functions with names like "hello.add". They are released
 * together with the script. Return false when the package can't start.
 */
bool
jz_package_init(jz_vm* vm);

static const jz_api* jz_package_api;

extern JZ_PACKAGE_EXPORT const jz_package_export jz_package_info;
const jz_package_export jz_package_info = {
  sizeof(jz_api),
  &jz_package_api,
  jz_package_init,
};

/* Explains why jz_package_init returns false */
JZ_PACKAGE_LOCAL void
jz_package_error(jz_vm* vm, const char* fmt, ...)
{
  char message[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(message, sizeof(message), fmt, ap);
  va_end(ap);
  jz_package_api->jz_package_error(vm, message);
}

JZ_PACKAGE_LOCAL void
jz_script_error(jz_script* script, const char* fmt, ...)
{
  char message[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(message, sizeof(message), fmt, ap);
  va_end(ap);
  jz_package_api->jz_script_error(script, message);
}

JZ_PACKAGE_LOCAL bool
jz_vm_register(jz_vm* vm,
               const char* name,
               const char* type,
               jz_external_fn fn,
               void* user,
               void (*release)(void* user))
{
  return jz_package_api->jz_vm_register(vm, name, type, fn, user, release);
}

JZ_PACKAGE_LOCAL jz_script*
jz_script_retain(jz_script* script)
{
  return jz_package_api->jz_script_retain(script);
}

JZ_PACKAGE_LOCAL void
jz_script_release(jz_script* script)
{
  jz_package_api->jz_script_release(script);
}

JZ_PACKAGE_LOCAL bool
jz_script_find(const jz_script* script,
               const char* name,
               const char* type,
               jz_value* out)
{
  return jz_package_api->jz_script_find(script, name, type, out);
}

JZ_PACKAGE_LOCAL bool
jz_call(jz_value function, jz_value* args, size_t arg_count, jz_value* out)
{
  return jz_package_api->jz_call(function, args, arg_count, out);
}

JZ_PACKAGE_LOCAL bool
jz_script_type_arg(const jz_script* script, size_t index, jz_name* out)
{
  return jz_package_api->jz_script_type_arg(script, index, out);
}

JZ_PACKAGE_LOCAL bool
jz_script_has_type(const jz_script* script, jz_id name)
{
  return jz_package_api->jz_script_has_type(script, name);
}

JZ_PACKAGE_LOCAL jz_value
jz_null(void)
{
  return jz_package_api->jz_null();
}

JZ_PACKAGE_LOCAL jz_value
jz_bool(bool value)
{
  return jz_package_api->jz_bool(value);
}

JZ_PACKAGE_LOCAL jz_value
jz_int(int32_t value)
{
  return jz_package_api->jz_int(value);
}

JZ_PACKAGE_LOCAL jz_value
jz_float(float value)
{
  return jz_package_api->jz_float(value);
}

JZ_PACKAGE_LOCAL bool
jz_new_string(const char* text, size_t length, jz_value* out)
{
  return jz_package_api->jz_new_string(text, length, out);
}

JZ_PACKAGE_LOCAL bool
jz_new_array(jz_value* out)
{
  return jz_package_api->jz_new_array(out);
}

JZ_PACKAGE_LOCAL bool
jz_new_dict(jz_value* out)
{
  return jz_package_api->jz_new_dict(out);
}

JZ_PACKAGE_LOCAL bool
jz_new_struct(jz_script* script, jz_id name, jz_value* out)
{
  return jz_package_api->jz_new_struct(script, name, out);
}

JZ_PACKAGE_LOCAL bool
jz_new_enum(jz_script* script, jz_id name, jz_id member, jz_value* out)
{
  return jz_package_api->jz_new_enum(script, name, member, out);
}

JZ_PACKAGE_LOCAL bool
jz_new_handle(jz_script* script,
              jz_id name,
              void* pointer,
              void (*release)(void* pointer),
              jz_value* out)
{
  return jz_package_api->jz_new_handle(script, name, pointer, release, out);
}

JZ_PACKAGE_LOCAL bool
jz_new_shared_handle(jz_script* script,
                     jz_id name,
                     void* pointer,
                     void* owner,
                     void (*release)(void* owner),
                     jz_value* out)
{
  return jz_package_api->jz_new_shared_handle(script, name, pointer, owner, release, out);
}

JZ_PACKAGE_LOCAL bool
jz_array_push(jz_value* array, jz_value value)
{
  return jz_package_api->jz_array_push(array, value);
}

JZ_PACKAGE_LOCAL bool
jz_dict_put(jz_value* dict, jz_value key, jz_value value)
{
  return jz_package_api->jz_dict_put(dict, key, value);
}

JZ_PACKAGE_LOCAL bool
jz_set_field(jz_value* target, jz_id field, jz_value value)
{
  return jz_package_api->jz_set_field(target, field, value);
}

JZ_PACKAGE_LOCAL jz_kind
jz_get_kind(jz_value value)
{
  return jz_package_api->jz_get_kind(value);
}

JZ_PACKAGE_LOCAL bool
jz_is_null(jz_value value)
{
  return jz_package_api->jz_is_null(value);
}

JZ_PACKAGE_LOCAL bool
jz_get_type(jz_value value, jz_name* out)
{
  return jz_package_api->jz_get_type(value, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_bool(jz_value value, bool* out)
{
  return jz_package_api->jz_get_bool(value, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_int(jz_value value, int32_t* out)
{
  return jz_package_api->jz_get_int(value, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_float(jz_value value, float* out)
{
  return jz_package_api->jz_get_float(value, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_string(jz_value value, const char** text, size_t* length)
{
  return jz_package_api->jz_get_string(value, text, length);
}

JZ_PACKAGE_LOCAL bool
jz_get_handle(jz_value value, jz_id name, void** out)
{
  return jz_package_api->jz_get_handle(value, name, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_handle_owner(jz_value value, jz_id name, void** out)
{
  return jz_package_api->jz_get_handle_owner(value, name, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_enum(jz_value value, jz_id name, jz_id* member)
{
  return jz_package_api->jz_get_enum(value, name, member);
}

JZ_PACKAGE_LOCAL bool
jz_get_member(jz_value value, jz_name* out)
{
  return jz_package_api->jz_get_member(value, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_field(jz_value value, jz_id field, jz_value* out)
{
  return jz_package_api->jz_get_field(value, field, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_field_at(jz_value value, size_t index, jz_name* name, jz_value* out)
{
  return jz_package_api->jz_get_field_at(value, index, name, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_count(jz_value value, size_t* out)
{
  return jz_package_api->jz_get_count(value, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_item(jz_value array, size_t index, jz_value* out)
{
  return jz_package_api->jz_get_item(array, index, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_entry(jz_value dict, jz_value key, jz_value* out)
{
  return jz_package_api->jz_get_entry(dict, key, out);
}

JZ_PACKAGE_LOCAL bool
jz_get_entry_at(jz_value dict, size_t index, jz_value* key, jz_value* out)
{
  return jz_package_api->jz_get_entry_at(dict, index, key, out);
}

JZ_PACKAGE_LOCAL jz_value
jz_retain(jz_value value)
{
  return jz_package_api->jz_retain(value);
}

JZ_PACKAGE_LOCAL void
jz_release(jz_value value)
{
  jz_package_api->jz_release(value);
}

#ifdef __cplusplus
}
#endif
