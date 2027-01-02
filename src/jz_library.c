#include "jz_library.h"

#include "jz_debug.h"
#include "jz_decode.h"
#include "jz_fs.h"
#include "jz_math.h"
#include "jz_process.h"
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

/* For arrays, strings and dictionaries */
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
                : args[0].tag == JZ_TAG_DICT ? jz_value_dict(args[0])->count
                                             : jz_value_array(args[0])->count;
  if (length > INT32_MAX) {
    jz_script_error(script, "The string is too long to count its characters");
    return false;
  }

  *result = jz_int((int32_t)length);
  return true;
}

/* Returns NULL if it isn't there */
static const char*
jz_library_find_text(const char* text,
                     const char* end,
                     const jz_string_object* wanted)
{
  if (wanted->length == 0) {
    return text;
  }

  while ((size_t)(end - text) >= wanted->length) {
    size_t starts = (size_t)(end - text) - wanted->length + 1;
    text = memchr(text, wanted->data[0], starts);
    if (!text || memcmp(text, wanted->data, wanted->length) == 0) {
      return text;
    }
    ++text;
  }

  return NULL;
}

static bool
jz_library_contains_text(const jz_value* args, jz_value* result)
{
  const jz_string_object* string = jz_value_string(args[0]);
  const char* end = string->data + string->length;
  *result = jz_bool(
    jz_library_find_text(string->data, end, jz_value_string(args[1])) != NULL);
  return true;
}

static bool
jz_library_starts_with(jz_script* script,
                       const jz_value* args,
                       size_t arg_count,
                       jz_value* result,
                       void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  const jz_string_object* string = jz_value_string(args[0]);
  const jz_string_object* start = jz_value_string(args[1]);
  *result = jz_bool(string->length >= start->length
                    && memcmp(string->data, start->data, start->length) == 0);
  return true;
}

static bool
jz_library_ends_with(jz_script* script,
                     const jz_value* args,
                     size_t arg_count,
                     jz_value* result,
                     void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  const jz_string_object* string = jz_value_string(args[0]);
  const jz_string_object* end = jz_value_string(args[1]);
  *result = jz_bool(string->length >= end->length
                    && memcmp(string->data + string->length - end->length,
                              end->data, end->length)
                         == 0);
  return true;
}

static bool
jz_library_is_space(char c)
{
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool
jz_library_trim(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  const jz_string_object* string = jz_value_string(args[0]);
  const char* start = string->data;
  const char* end = start + string->length;
  while (start < end && jz_library_is_space(*start)) {
    ++start;
  }
  while (start < end && jz_library_is_space(end[-1])) {
    --end;
  }
  return jz_new_string(start, (size_t)(end - start), result);
}

static bool
jz_library_replace(jz_script* script,
                   const jz_value* args,
                   size_t arg_count,
                   jz_value* result,
                   void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  const jz_string_object* string = jz_value_string(args[0]);
  const jz_string_object* old = jz_value_string(args[1]);
  const char* start = string->data;
  const char* end = start + string->length;
  bool ok = jz_new_string("", 0, result);
  while (ok && start) {
    const char* next =
      old->length > 0 ? jz_library_find_text(start, end, old) : NULL;
    ok = jz_string_extend(result, start, (size_t)((next ? next : end) - start))
      && (!next || jz_string_append(result, args[2]));
    start = next ? next + old->length : NULL;
  }
  return ok;
}

/*
 * The registers of the arguments belong to the call, and nothing reads them
 * afterwards. So what only they own can change in place.
 */
static jz_value
jz_library_take(const jz_value* arg)
{
  return jz_value_take((jz_value*)arg);
}

static bool
jz_library_slice(jz_script* script,
                 const jz_value* args,
                 size_t arg_count,
                 jz_value* result,
                 void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  if (args[0].tag == JZ_TAG_STRING) {
    return jz_string_slice(args[0], args[1].i32, args[2].i32, result);
  }

  *result = jz_library_take(&args[0]);
  return jz_array_slice(result, args[1].i32, args[2].i32);
}

/* Nothing between two characters means every one of them */
static bool
jz_library_split(jz_script* script,
                 const jz_value* args,
                 size_t arg_count,
                 jz_value* result,
                 void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  const jz_string_object* string = jz_value_string(args[0]);
  const jz_string_object* separator = jz_value_string(args[1]);
  bool by_character = separator->length == 0;
  if (!jz_array_new(by_character ? jz_string_count(args[0]) : 0, result)) {
    return false;
  }

  const char* start = string->data;
  const char* end = start + string->length;
  while (!by_character || start < end) {
    const char* next = by_character
                       ? start + 1
                       : jz_library_find_text(start, end, separator);
    while (by_character && next < end && jz_utf8_is_continuation(*next)) {
      ++next;
    }
    jz_value part;
    if (!jz_new_string(start, (size_t)((next ? next : end) - start), &part)
        || !jz_array_push(result, part)) {
      return false;
    }
    if (!next) {
      break;
    }
    start = next + separator->length;
  }
  return true;
}

static bool
jz_library_join(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  const jz_array_object* array = jz_value_array(args[0]);
  bool ok = jz_new_string("", 0, result);
  for (size_t i = 0; ok && i < array->count; ++i) {
    ok = (i == 0 || jz_string_append(result, args[1]))
      && jz_string_append(result, array->items[i]);
  }
  return ok;
}

static bool
jz_library_to_int(jz_script* script,
                  const jz_value* args,
                  size_t arg_count,
                  jz_value* result,
                  void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  const jz_string_object* text = jz_value_string(args[0]);
  int32_t value;
  if (jz_text_to_int(text->data, text->length, &value)) {
    *result = jz_int(value);
  }
  return true;
}

static bool
jz_library_to_float(jz_script* script,
                    const jz_value* args,
                    size_t arg_count,
                    jz_value* result,
                    void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  const jz_string_object* text = jz_value_string(args[0]);
  float value;
  if (jz_text_to_float(text->data, text->length, &value)) {
    *result = jz_float(value);
  }
  return true;
}

static bool
jz_library_keys(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  const jz_dict_object* dict = jz_value_dict(args[0]);
  if (!jz_array_new(dict->count, result)) {
    return false;
  }

  jz_array_object* keys = jz_value_array(*result);
  for (size_t i = 0; i < dict->count; ++i) {
    keys->items[keys->count++] = jz_value_copy(dict->entries[i].key);
  }
  return true;
}

static bool
jz_library_without(jz_script* script,
                   const jz_value* args,
                   size_t arg_count,
                   jz_value* result,
                   void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  *result = jz_library_take(&args[0]);
  return jz_dict_remove(result, args[1]);
}

static bool
jz_library_with(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)arg_count;
  (void)user;
  if (args[0].tag == JZ_TAG_DICT) {
    *result = jz_library_take(&args[0]);
    jz_value key = jz_library_take(&args[1]);
    jz_value value = jz_library_take(&args[2]);
    if (!jz_dict_set(result, key, value)) {
      jz_value_clear(&key);
      jz_value_clear(&value);
      return false;
    }
    return true;
  }

  size_t count = jz_value_array(args[0])->count;
  int32_t index = args[1].i32;
  if (index < 0 || (size_t)index >= count) {
    jz_script_error(script,
                    "The index %d is out of range, the array has %zu item%s",
                    index, count, count == 1 ? "" : "s");
    return false;
  }

  *result = jz_library_take(&args[0]);
  if (!jz_array_make_unique(result, 0)) {
    return false;
  }
  jz_value* item = &jz_value_array(*result)->items[index];
  jz_value_clear(item);
  *item = jz_library_take(&args[2]);
  return true;
}

/* NaN comes last, because qsort needs an order for everything */
static int
jz_library_compare(const void* a, const void* b)
{
  jz_value lhs = *(const jz_value*)a;
  jz_value rhs = *(const jz_value*)b;
  switch (lhs.tag) {
    case JZ_TAG_STRING:
      return jz_string_compare(lhs, rhs);
    case JZ_TAG_FLOAT: {
      bool lhs_is_nan = lhs.f32 != lhs.f32;
      bool rhs_is_nan = rhs.f32 != rhs.f32;
      return lhs_is_nan || rhs_is_nan
             ? lhs_is_nan - rhs_is_nan
             : (lhs.f32 > rhs.f32) - (lhs.f32 < rhs.f32);
    }
    default:
      return (lhs.i32 > rhs.i32) - (lhs.i32 < rhs.i32);
  }
}

static bool
jz_library_sort(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)script;
  (void)arg_count;
  (void)user;
  *result = jz_library_take(&args[0]);
  if (!jz_array_make_unique(result, 0)) {
    return false;
  }

  jz_array_object* array = jz_value_array(*result);
  if (array->count > 1) {
    qsort(array->items, array->count, sizeof(*array->items),
          jz_library_compare);
  }
  return true;
}

/*
 * Merges two sorted parts, from `start` to `middle` and from there to `end`.
 * Any answers of the function lead to an order with the same items.
 */
static bool
jz_library_merge(jz_callback* callback,
                 const jz_value* from,
                 jz_value* to,
                 size_t start,
                 size_t middle,
                 size_t end)
{
  size_t left = start;
  size_t right = middle;
  for (size_t i = start; i < end; ++i) {
    bool takes_right = left == middle;
    if (left < middle && right < end) {
      callback->args[0] = jz_value_copy(from[right]);
      callback->args[1] = jz_value_copy(from[left]);
      jz_value answer;
      if (!jz_callback_call(callback, &answer)
          || !jz_get_bool(answer, &takes_right)) {
        return false;
      }
    }
    to[i] = from[takes_right ? right++ : left++];
  }
  return true;
}

/* Items that are equal stay in the same order */
static bool
jz_library_sort_by(jz_script* script,
                   const jz_value* args,
                   size_t arg_count,
                   jz_value* result,
                   void* user)
{
  (void)arg_count;
  (void)user;
  jz_callback callback;
  if (!jz_callback_init(&callback, script, args[1])) {
    return false;
  }

  *result = jz_library_take(&args[0]);
  if (!jz_array_make_unique(result, 0)) {
    return false;
  }

  jz_array_object* array = jz_value_array(*result);
  size_t count = array->count;
  if (count < 2) {
    return true;
  }
  jz_value* other = malloc(count * sizeof(*other));
  if (!other) {
    return false;
  }

  bool ok = true;
  jz_value* from = array->items;
  jz_value* to = other;
  for (size_t size = 1; size < count && ok; size *= 2) {
    for (size_t start = 0; start < count && ok; start += 2 * size) {
      size_t middle = start + size < count ? start + size : count;
      size_t end = middle + size < count ? middle + size : count;
      ok = jz_library_merge(&callback, from, to, start, middle, end);
    }
    if (ok) {
      jz_value* sorted = to;
      to = from;
      from = sorted;
    }
  }

  /* `from` has every item once, even after a failure */
  if (from == other) {
    memcpy(array->items, other, count * sizeof(*other));
  }
  free(other);
  return ok;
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
  if (args[0].tag == JZ_TAG_STRING) {
    return jz_library_contains_text(args, result);
  }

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
    {".startsWith", jz_library_starts_with},
    {".endsWith", jz_library_ends_with},
    {".trim", jz_library_trim},
    {".replace", jz_library_replace},
    {".reverse", jz_library_reverse},
    {".slice", jz_library_slice},
    {".split", jz_library_split},
    {".join", jz_library_join},
    {".toInt", jz_library_to_int},
    {".toFloat", jz_library_to_float},
    {".keys", jz_library_keys},
    {".without", jz_library_without},
    {".with", jz_library_with},
    {".sort", jz_library_sort},
    {".sortBy", jz_library_sort_by},
    {".range", jz_library_range},
    {".find", jz_library_find},
    {".any", jz_library_any},
    {".all", jz_library_all},
    {".filter", jz_library_filter},
    {".map", jz_library_map},
    {".reduce", jz_library_reduce},
    {"fs.normalize", jz_fs_normalize},
    {"fs.read", jz_fs_read},
    {"fs.write", jz_fs_write},
    {"fs.append", jz_fs_append},
    {"fs.exists", jz_fs_exists},
    {"fs.remove", jz_fs_remove},
    {"fs.rename", jz_fs_rename},
    {"fs.copy", jz_fs_copy},
    {"fs.list", jz_fs_list},
    {"fs.createDirectory", jz_fs_create_directory},
    {"json.encode", jz_library_encode},
    {"json.pretty", jz_library_pretty},
    {"json.decode", jz_json_decode},
    {"process.args", jz_library_args},
    {"process.environment", jz_process_environment},
    {"process.run", jz_process_run},
    {"process.fail", jz_process_fail},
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

  return jz_math_register(vm);
}
