#pragma once

#include "jz.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What the library of a package gets from the program that loads it, because
 * they have to share one Jazz. Both have to be built with the same version.
 */
typedef struct
{
  /* These two have a message without placeholders */
  void (*jz_package_error)(jz_vm* vm, const char* message);
  void (*jz_script_error)(jz_script* script, const char* message);
  bool (*jz_vm_register)(jz_vm* vm,
                         const char* name,
                         const char* type,
                         jz_external_fn fn,
                         void* user,
                         void (*release)(void* user));
  jz_script* (*jz_script_retain)(jz_script* script);
  void (*jz_script_release)(jz_script* script);
  bool (*jz_script_find)(const jz_script* script,
                         const char* name,
                         const char* type,
                         jz_value* out);
  bool (*jz_call)(jz_value function,
                  jz_value* args,
                  size_t arg_count,
                  jz_value* out);
  bool (*jz_script_type_arg)(const jz_script* script,
                             size_t index,
                             jz_name* out);
  bool (*jz_script_has_type)(const jz_script* script, jz_id name);
  jz_value (*jz_null)(void);
  jz_value (*jz_bool)(bool value);
  jz_value (*jz_int)(int32_t value);
  jz_value (*jz_float)(float value);
  bool (*jz_new_string)(const char* text, size_t length, jz_value* out);
  bool (*jz_new_array)(jz_value* out);
  bool (*jz_new_dict)(jz_value* out);
  bool (*jz_new_struct)(jz_script* script, jz_id name, jz_value* out);
  bool (*jz_new_enum)(jz_script* script,
                      jz_id name,
                      jz_id member,
                      jz_value* out);
  bool (*jz_new_handle)(jz_script* script,
                        jz_id name,
                        void* pointer,
                        void (*release)(void* pointer),
                        jz_value* out);
  bool (*jz_new_shared_handle)(jz_script* script,
                               jz_id name,
                               void* pointer,
                               void* owner,
                               void (*release)(void* owner),
                               jz_value* out);
  bool (*jz_array_push)(jz_value* array, jz_value value);
  bool (*jz_dict_put)(jz_value* dict, jz_value key, jz_value value);
  bool (*jz_set_field)(jz_value* target, jz_id field, jz_value value);
  jz_kind (*jz_get_kind)(jz_value value);
  bool (*jz_is_null)(jz_value value);
  bool (*jz_get_type)(jz_value value, jz_name* out);
  bool (*jz_get_bool)(jz_value value, bool* out);
  bool (*jz_get_int)(jz_value value, int32_t* out);
  bool (*jz_get_float)(jz_value value, float* out);
  bool (*jz_get_string)(jz_value value, const char** text, size_t* length);
  bool (*jz_get_handle)(jz_value value, jz_id name, void** out);
  bool (*jz_get_handle_owner)(jz_value value, jz_id name, void** out);
  bool (*jz_get_enum)(jz_value value, jz_id name, jz_id* member);
  bool (*jz_get_member)(jz_value value, jz_name* out);
  bool (*jz_get_field)(jz_value value, jz_id field, jz_value* out);
  bool (*jz_get_field_at)(jz_value value,
                          size_t index,
                          jz_name* name,
                          jz_value* out);
  bool (*jz_get_count)(jz_value value, size_t* out);
  bool (*jz_get_item)(jz_value array, size_t index, jz_value* out);
  bool (*jz_get_entry)(jz_value dict, jz_value key, jz_value* out);
  bool (*jz_get_entry_at)(jz_value dict,
                          size_t index,
                          jz_value* key,
                          jz_value* out);
  jz_value (*jz_retain)(jz_value value);
  void (*jz_release)(jz_value value);
} jz_api;

/* A library exports one of these, which is called jz_package_info */
typedef struct
{
  size_t size; /* Of jz_api, to notice other versions */
  const jz_api** api; /* Where the program puts the functions */
  bool (*init)(jz_vm* vm);
} jz_package_export;

#ifdef __cplusplus
}
#endif
