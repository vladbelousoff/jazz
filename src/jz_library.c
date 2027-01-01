#include "jz_library.h"

#include "jz_debug.h"
#include "jz_fs.h"
#include "jz_syntax.h"
#include "jz_system.h"
#include "jz_utf8.h"
#include "jz_util.h"
#include "jz_value.h"
#include "jz_value_json.h"
#include "jz_vm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The checker declares the builtins, so their arguments are right. The ones that
 * need an import don't trust them, because the host can load another file.
 */

/* A debugger can be far away from the terminal, so it gets a copy */
static bool
jz_library_show(const jz_script* script,
                FILE* stream,
                jz_value value,
                const char* end)
{
  jz_debugger* debugger = jz_vm_debugger(script->vm);
  if (debugger) {
    jz_debugger_print(debugger, stream == stderr, value, end);
  }
  return jz_value_print(stream, value, end);
}

static bool
jz_library_print(jz_script* script,
                 const jz_value* args,
                 size_t arg_count,
                 jz_value* result,
                 void* user)
{
  (void)result;
  (void)arg_count;
  (void)user;
  return jz_library_show(script, stdout, args[0], "\n");
}

/* What was printed so far has to be visible while the program waits */
static bool
jz_library_read_line(jz_script* script, jz_value* result)
{
  if (fflush(stdout) != 0) {
    return false;
  }

  char* line;
  size_t length;
  int error = jz_system_read_line(&line, &length);
  bool ok = false;
  if (error) {
    jz_script_error(script, "Can't read the input: %s", strerror(error));
  } else if (!line) {
    ok = true; /* The result stays null */
  } else if (!jz_utf8_is_text(line, length)) {
    jz_script_error(script, "The input isn't UTF-8 text");
  } else {
    ok = jz_new_string(line, length, result);
  }

  free(line);
  return ok;
}

static bool
jz_library_input(jz_script* script,
                 const jz_value* args,
                 size_t arg_count,
                 jz_value* result,
                 void* user)
{
  (void)args;
  (void)arg_count;
  (void)user;
  return jz_library_read_line(script, result);
}

static bool
jz_library_prompt(jz_script* script,
                  const jz_value* args,
                  size_t arg_count,
                  jz_value* result,
                  void* user)
{
  (void)arg_count;
  (void)user;
  return jz_library_show(script, stdout, args[0], "") && jz_library_read_line(script, result);
}

static bool
jz_library_write(jz_script* script,
                 const jz_value* args,
                 size_t arg_count,
                 jz_value* result,
                 void* user)
{
  (void)result;
  (void)user;
  return arg_count == 1 && jz_library_show(script, stdout, args[0], "");
}

static bool
jz_library_error(jz_script* script,
                 const jz_value* args,
                 size_t arg_count,
                 jz_value* result,
                 void* user)
{
  (void)result;
  (void)user;
  return arg_count == 1 && jz_library_show(script, stderr, args[0], "\n");
}

/* Only the host knows the arguments, so it replaces this if it has some */
static bool
jz_library_args(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)script;
  (void)args;
  (void)arg_count;
  (void)user;
  return jz_new_array(result);
}

static bool
jz_library_to_string(jz_script* script,
                     const jz_value* args,
                     size_t arg_count,
                     jz_value* result,
                     void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  return jz_value_to_string(args[0], result);
}

static bool
jz_library_format(jz_script* script,
                  const jz_value* args,
                  size_t arg_count,
                  jz_value* result,
                  void* user)
{
  (void)arg_count;
  (void)user;
  const jz_string_object* text = jz_value_string(args[0]);
  const jz_array_object* values = jz_value_array(args[1]);
  char error[128];
  if (!jz_format_check(text->data, text->length, values->count, error,
                       sizeof(error))) {
    jz_script_error(script, "%s", error);
    return false;
  }

  return jz_value_format(args[0], values, result);
}

/* For arrays and strings */
static bool
jz_library_length(jz_script* script,
                  const jz_value* args,
                  size_t arg_count,
                  jz_value* result,
                  void* user)
{
  (void)arg_count;
  (void)user;
  size_t length = args[0].tag == JZ_TAG_STRING
                  ? jz_string_count(args[0])
                  : jz_value_array(args[0])->count;
  if (length > INT32_MAX) {
    jz_script_error(script, "The string is too long to count its characters");
    return false;
  }

  *result = jz_int((int32_t)length);
  return true;
}

static bool
jz_library_contains(jz_script* script,
                    const jz_value* args,
                    size_t arg_count,
                    jz_value* result,
                    void* user)
{
  (void)arg_count;
  (void)user;
  bool found = false;
  const jz_array_object* array = jz_value_array(args[0]);
  for (size_t i = 0; i < array->count && !found; ++i) {
    if (!jz_value_equal(array->items[i], args[1], &found)) {
      jz_script_error(script, "The values are nested too deeply to compare");
      return false;
    }
  }

  *result = jz_bool(found);
  return true;
}

static bool
jz_library_reverse(jz_script* script,
                   const jz_value* args,
                   size_t arg_count,
                   jz_value* result,
                   void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  const jz_array_object* array = jz_value_array(args[0]);
  if (!jz_array_new(array->count, result)) {
    return false;
  }

  jz_array_object* reversed = jz_value_array(*result);
  for (size_t i = array->count; i > 0; --i) {
    reversed->items[reversed->count++] = jz_value_copy(array->items[i - 1]);
  }
  return true;
}

static bool
jz_library_range(jz_script* script,
                 const jz_value* args,
                 size_t arg_count,
                 jz_value* result,
                 void* user)
{
  (void)arg_count;
  (void)user;
  int32_t start = args[0].i32;
  int32_t end = args[1].i32;
  size_t count = end > start ? (size_t)((int64_t)end - start) : 0;
  if (!jz_array_new(count, result)) {
    jz_script_error(script, "Out of memory");
    return false;
  }

  jz_array_object* array = jz_value_array(*result);
  jz_value* items = array->items;
  for (size_t i = 0; i < count; ++i) {
    items[i] = (jz_value){.tag = JZ_TAG_INT, .i32 = start + (int32_t)i};
  }
  array->count = count;
  return true;
}

static bool
jz_library_test(jz_callback* callback, jz_value item, bool* out)
{
  callback->args[0] = jz_value_copy(item);
  jz_value result;
  return jz_callback_call(callback, &result) && jz_get_bool(result, out);
}

/* Returns the index of the first item with this result, or the count */
static bool
jz_library_search(jz_script* script, const jz_value* args, bool wanted, size_t* out)
{
  jz_callback callback;
  if (!jz_callback_init(&callback, script, args[1])) {
    return false;
  }

  const jz_array_object* array = jz_value_array(args[0]);
  size_t i = 0;
  for (; i < array->count; ++i) {
    bool matches;
    if (!jz_library_test(&callback, array->items[i], &matches)) {
      return false;
    }
    if (matches == wanted) {
      break;
    }
  }

  *out = i;
  return true;
}

static bool
jz_library_find(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)arg_count;
  (void)user;
  size_t index;
  if (!jz_library_search(script, args, true, &index)) {
    return false;
  }

  const jz_array_object* array = jz_value_array(args[0]);
  if (index < array->count) {
    *result = jz_value_copy(array->items[index]);
  }
  return true;
}

static bool
jz_library_any(jz_script* script,
               const jz_value* args,
               size_t arg_count,
               jz_value* result,
               void* user)
{
  (void)arg_count;
  (void)user;
  size_t index;
  if (!jz_library_search(script, args, true, &index)) {
    return false;
  }

  *result = jz_bool(index < jz_value_array(args[0])->count);
  return true;
}

static bool
jz_library_all(jz_script* script,
               const jz_value* args,
               size_t arg_count,
               jz_value* result,
               void* user)
{
  (void)arg_count;
  (void)user;
  size_t index;
  if (!jz_library_search(script, args, false, &index)) {
    return false;
  }

  *result = jz_bool(index == jz_value_array(args[0])->count);
  return true;
}

static bool
jz_library_filter(jz_script* script,
                  const jz_value* args,
                  size_t arg_count,
                  jz_value* result,
                  void* user)
{
  (void)arg_count;
  (void)user;
  jz_callback callback;
  if (!jz_callback_init(&callback, script, args[1]) || !jz_array_new(0, result)) {
    return false;
  }

  const jz_array_object* array = jz_value_array(args[0]);
  for (size_t i = 0; i < array->count; ++i) {
    bool keep;
    if (!jz_library_test(&callback, array->items[i], &keep)) {
      return false;
    }
    if (keep && !jz_array_push(result, jz_value_copy(array->items[i]))) {
      return false;
    }
  }
  return true;
}

static bool
jz_library_map(jz_script* script,
               const jz_value* args,
               size_t arg_count,
               jz_value* result,
               void* user)
{
  (void)arg_count;
  (void)user;
  const jz_array_object* array = jz_value_array(args[0]);
  jz_callback callback;
  if (!jz_callback_init(&callback, script, args[1])
      || !jz_array_new(array->count, result)) {
    return false;
  }

  jz_array_object* mapped = jz_value_array(*result);
  for (size_t i = 0; i < array->count; ++i) {
    callback.args[0] = jz_value_copy(array->items[i]);
    if (!jz_callback_call(&callback, &mapped->items[i])) {
      return false;
    }
    ++mapped->count;
  }
  return true;
}

static bool
jz_library_reduce(jz_script* script,
                  const jz_value* args,
                  size_t arg_count,
                  jz_value* result,
                  void* user)
{
  (void)arg_count;
  (void)user;
  jz_callback callback;
  if (!jz_callback_init(&callback, script, args[2])) {
    return false;
  }

  const jz_array_object* array = jz_value_array(args[0]);
  *result = jz_value_copy(args[1]);
  for (size_t i = 0; i < array->count; ++i) {
    callback.args[0] = jz_value_take(result);
    callback.args[1] = jz_value_copy(array->items[i]);
    if (!jz_callback_call(&callback, result)) {
      return false;
    }
  }
  return true;
}

static bool
jz_library_encode(jz_script* script,
                  const jz_value* args,
                  size_t arg_count,
                  jz_value* result,
                  void* user)
{
  (void)script;
  (void)user;
  return arg_count == 1
      && jz_value_json_string(args[0], JZ_JSON_COMPACT, result);
}

static bool
jz_library_pretty(jz_script* script,
                  const jz_value* args,
                  size_t arg_count,
                  jz_value* result,
                  void* user)
{
  (void)script;
  (void)user;
  jz_id indent;
  if (arg_count != 2
      || !jz_get_enum(args[1], jz_id_of("json.Indent"), &indent)) {
    return false;
  }

  jz_json_style style = indent == jz_id_of("TwoSpaces")
                        ? JZ_JSON_TWO_SPACES
                        : JZ_JSON_FOUR_SPACES;
  return jz_value_json_string(args[0], style, result);
}

bool
jz_library_register(jz_vm* vm)
{
  static const struct
  {
    const char* name;
    jz_external_fn fn;
  } functions[] = {
    {"print", jz_library_print},
    {"input", jz_library_input},
    {"prompt", jz_library_prompt},
    {".toString", jz_library_to_string},
    {".format", jz_library_format},
    {".length", jz_library_length},
    {".contains", jz_library_contains},
    {".reverse", jz_library_reverse},
    {".range", jz_library_range},
    {".find", jz_library_find},
    {".any", jz_library_any},
    {".all", jz_library_all},
    {".filter", jz_library_filter},
    {".map", jz_library_map},
    {".reduce", jz_library_reduce},
    {"fs.read", jz_fs_read},
    {"fs.write", jz_fs_write},
    {"fs.append", jz_fs_append},
    {"fs.exists", jz_fs_exists},
    {"fs.remove", jz_fs_remove},
    {"fs.list", jz_fs_list},
    {"fs.createDirectory", jz_fs_create_directory},
    {"json.encode", jz_library_encode},
    {"json.pretty", jz_library_pretty},
    {"process.args", jz_library_args},
    {"console.write", jz_library_write},
    {"console.error", jz_library_error},
    {"syntax.tokenize", jz_syntax_tokenize},
    {"syntax.tokenizeFile", jz_syntax_tokenize_file},
    {"syntax.parse", jz_syntax_parse},
    {"syntax.parseFile", jz_syntax_parse_file},
  };

  for (size_t i = 0; i < jz_countof(functions); ++i) {
    if (!jz_vm_register(vm, functions[i].name, NULL, functions[i].fn, NULL,
                        NULL)) {
      return false;
    }
  }

  return true;
}
