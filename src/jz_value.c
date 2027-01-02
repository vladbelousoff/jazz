#include "jz_value.h"

#include "jz_bytecode.h"
#include "jz_memory.h"
#include "jz_utf8.h"
#include "jz_value_json.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define JZ_VALUE_MAX_DEPTH 4096

#define JZ_ARRAY_CAPACITY_MIN 4

JZ_THREAD_LOCAL jz_struct_table jz_structs;

static void*
jz_object_new(size_t size, jz_tag tag, jz_value* out)
{
  jz_object* object = malloc(size);
  if (!object) {
    return NULL;
  }

  *object = (jz_object){.count = 1, .tag = tag};
  *out = jz_value_from_pointer(tag, object);
  return object;
}

static bool
jz_structs_reserve(jz_struct_table* table)
{
  if (table->first_free || table->count < table->capacity) {
    return true;
  }

  if (table->count == UINT32_MAX) {
    return false;
  }

  jz_struct_slot* slots = jz_grow(table->slots, &table->capacity,
                                  (size_t)table->count + 1, sizeof(*slots));
  if (!slots) {
    return false;
  }

  table->slots = slots;
  return true;
}

/* Leaves everything after the common part to the caller */
static void*
jz_instance_new(size_t size, const jz_struct_info* info, jz_value* out)
{
  jz_struct_table* table = &jz_structs;
  if (!jz_structs_reserve(table)) {
    return NULL;
  }

  jz_instance* instance = malloc(size);
  if (!instance) {
    return NULL;
  }

  uint32_t index;
  if (table->first_free) {
    index = table->first_free - 1;
    table->first_free = table->slots[index].next_free;
  } else {
    index = table->count++;
    table->slots[index].nonce = 0;
  }

  jz_struct_slot* slot = &table->slots[index];
  slot->instance = instance;
  ++table->live_count;
  *instance = (jz_instance){
    .object = {.count = 1, .tag = JZ_TAG_STRUCT},
    .info = info,
    .index = index,
  };
  *out = (jz_value){
    .tag = JZ_TAG_STRUCT,
    .nonce = slot->nonce & JZ_NONCE_MAX,
    .index = index,
  };
  return instance;
}

/* A slot that ran out of nonces is not used again */
static void
jz_structs_remove(jz_struct_table* table, uint32_t index)
{
  jz_struct_slot* slot = &table->slots[index];
  slot->instance = NULL;
  if (++slot->nonce <= JZ_NONCE_MAX) {
    slot->next_free = table->first_free;
    table->first_free = index + 1;
  }
  --table->live_count;
}

void
jz_structs_trim(void)
{
  if (jz_structs.slots && jz_structs.live_count == 0
      && jz_structs.releasing == 0) {
    free(jz_structs.slots);
    jz_structs = (jz_struct_table){0};
  }
}

/* Queues the value instead of recursing, since values can nest deeply */
static void
jz_object_drop(jz_object** pending, jz_value value)
{
  jz_object* object = jz_value_object(value);
  if (object && --object->count == 0) {
    object->next = *pending;
    *pending = object;
  }
}

void
jz_object_destroy(jz_object* object)
{
  jz_object* pending = object;
  pending->next = NULL;

  while (pending) {
    object = pending;
    pending = object->next;

    switch (object->tag) {
      case JZ_TAG_ARRAY: {
        jz_array_object* array = (jz_array_object*)object;
        for (size_t i = 0; i < array->count; ++i) {
          if (jz_value_is_object(array->items[i])) {
            jz_object_drop(&pending, array->items[i]);
          }
        }
        if (array->items != array->first) {
          free(array->items);
        }
        break;
      }
      case JZ_TAG_DICT: {
        jz_dict_object* dict = (jz_dict_object*)object;
        for (size_t i = 0; i < dict->count; ++i) {
          jz_object_drop(&pending, dict->entries[i].key);
          jz_object_drop(&pending, dict->entries[i].value);
        }
        free(dict->entries);
        free(dict->slots);
        break;
      }
      case JZ_TAG_CLOSURE: {
        const jz_closure_object* closure = (jz_closure_object*)object;
        for (size_t i = 0; i < closure->count; ++i) {
          jz_object_drop(&pending, closure->captures[i]);
        }
        break;
      }
      case JZ_TAG_VARIANT: {
        const jz_variant_object* variant = (jz_variant_object*)object;
        for (size_t i = 0; i < variant->member->values.count; ++i) {
          jz_object_drop(&pending, variant->values[i]);
        }
        break;
      }
      case JZ_TAG_STRUCT: {
        const jz_instance* instance = (jz_instance*)object;
        jz_structs_remove(&jz_structs, instance->index);
        if (instance->info->kind == JZ_STRUCT_EXTERNAL) {
          const jz_external_object* external = (jz_external_object*)object;
          if (external->release) {
            ++jz_structs.releasing;
            external->release(external->owner ? external->owner
                                              : external->pointer);
            --jz_structs.releasing;
          }
          break;
        }
        const jz_struct_object* fields = (jz_struct_object*)object;
        for (size_t i = 0; i < instance->info->fields.count; ++i) {
          jz_object_drop(&pending, fields->fields[i]);
        }
        break;
      }
      default:
        break;
    }

    free(object);
  }
}

/* The caller fills in the text, only the terminator is set */
static jz_string_object*
jz_string_new(size_t length, jz_value* out)
{
  if (length > SIZE_MAX - sizeof(jz_string_object) - 1) {
    return NULL;
  }

  size_t size = sizeof(jz_string_object) + length + 1;
  jz_string_object* string = jz_object_new(size, JZ_TAG_STRING, out);
  if (string) {
    string->length = length;
    string->capacity = length;
    string->hash = 0;
    string->char_count = 0;
    string->char_index = 0;
    string->char_offset = 0;
    string->data[length] = 0;
  }

  return string;
}

bool
jz_new_string(const char* text, size_t length, jz_value* out)
{
  jz_string_object* string = jz_string_new(length, out);
  if (!string) {
    return false;
  }

  if (length > 0) {
    memcpy(string->data, text, length);
  }
  return true;
}

/* Bytes of UTF-8 have the same order as the characters */
int
jz_string_compare(jz_value a, jz_value b)
{
  const jz_string_object* lhs = jz_value_string(a);
  const jz_string_object* rhs = jz_value_string(b);
  size_t length = lhs->length < rhs->length ? lhs->length : rhs->length;
  int order = memcmp(lhs->data, rhs->data, length);
  return order ? order : (lhs->length > rhs->length) - (lhs->length < rhs->length);
}

bool
jz_string_concat(jz_value a, jz_value b, jz_value* out)
{
  const jz_string_object* lhs = jz_value_string(a);
  const jz_string_object* rhs = jz_value_string(b);
  if (rhs->length > SIZE_MAX - lhs->length) {
    return false;
  }

  jz_string_object* string = jz_string_new(lhs->length + rhs->length, out);
  if (!string) {
    return false;
  }

  memcpy(string->data, lhs->data, lhs->length);
  memcpy(string->data + lhs->length, rhs->data, rhs->length);
  return true;
}

/* Nothing else can use the string */
static bool
jz_string_extend(jz_value* value, const char* text, size_t text_length)
{
  jz_string_object* string = jz_value_string(*value);
  size_t limit = SIZE_MAX - sizeof(jz_string_object) - 1;
  if (text_length > limit - string->length) {
    return false;
  }

  size_t length = string->length + text_length;
  if (length > string->capacity) {
    size_t capacity = length <= limit / 2 ? length + length / 2 : length;
    string = realloc(string, sizeof(jz_string_object) + capacity + 1);
    if (!string) {
      return false;
    }
    string->capacity = capacity;
    *value = jz_value_from_pointer(JZ_TAG_STRING, string);
  }

  memcpy(string->data + string->length, text, text_length);
  string->length = length;
  string->hash = 0;
  string->char_count = 0;
  string->data[length] = 0;
  return true;
}

bool
jz_string_append(jz_value* value, jz_value other)
{
  if (jz_value_string(*value)->object.count > 1) {
    jz_value joined;
    if (!jz_string_concat(*value, other, &joined)) {
      return false;
    }
    jz_value_clear(value);
    *value = joined;
    return true;
  }

  const jz_string_object* tail = jz_value_string(other);
  return jz_string_extend(value, tail->data, tail->length);
}

/* Where the next character starts. Also stops at the end of invalid UTF-8 */
static size_t
jz_string_next(const jz_string_object* string, size_t offset)
{
  do {
    ++offset;
  } while (offset < string->length
           && jz_utf8_is_continuation(string->data[offset]));
  return offset;
}

size_t
jz_string_count(jz_value value)
{
  jz_string_object* string = jz_value_string(value);
  if (string->char_count == 0) {
    for (size_t i = 0; i < string->length; ++i) {
      string->char_count +=
        i == 0 || !jz_utf8_is_continuation(string->data[i]);
    }
  }

  return string->char_count;
}

/* Where a character starts. It isn't far from the last one in most cases */
static size_t
jz_string_seek(jz_value value, size_t index)
{
  jz_string_object* string = jz_value_string(value);
  if (jz_string_count(value) == string->length) {
    return index;
  }

  size_t at = string->char_index;
  size_t offset = string->char_offset;
  if (index < at / 2) {
    at = 0;
    offset = 0;
  }
  for (; at < index; ++at) {
    offset = jz_string_next(string, offset);
  }
  for (; at > index; --at) {
    do {
      --offset;
    } while (offset > 0 && jz_utf8_is_continuation(string->data[offset]));
  }

  string->char_index = at;
  string->char_offset = offset;
  return offset;
}

bool
jz_string_char(jz_value value, size_t index, jz_value* out)
{
  const jz_string_object* string = jz_value_string(value);
  size_t offset = jz_string_seek(value, index);
  return jz_new_string(string->data + offset,
                       jz_string_next(string, offset) - offset, out);
}

static void
jz_clamp_range(size_t count, int32_t start, int32_t end, size_t* from, size_t* to)
{
  *from = start < 0 ? 0 : (size_t)start < count ? (size_t)start : count;
  *to = end < 0 ? 0 : (size_t)end < count ? (size_t)end : count;
  if (*to < *from) {
    *to = *from;
  }
}

bool
jz_string_slice(jz_value value, int32_t start, int32_t end, jz_value* out)
{
  const jz_string_object* string = jz_value_string(value);
  size_t count = jz_string_count(value);
  size_t from;
  size_t to;
  jz_clamp_range(count, start, end, &from, &to);
  if (from == to) {
    return jz_new_string("", 0, out);
  }

  size_t first = jz_string_seek(value, from);
  size_t last = to < count ? jz_string_seek(value, to) : string->length;
  return jz_new_string(string->data + first, last - first, out);
}

static bool
jz_is_digit(char c)
{
  return c >= '0' && c <= '9';
}

bool
jz_text_to_int(const char* text, size_t length, int32_t* out)
{
  bool is_negative = length > 0 && text[0] == '-';
  size_t i = is_negative;
  if (i == length) {
    return false;
  }

  int64_t value = 0;
  for (; i < length; ++i) {
    value = value * 10 + (text[i] - '0');
    if (!jz_is_digit(text[i]) || value > (int64_t)INT32_MAX + is_negative) {
      return false;
    }
  }

  *out = (int32_t)(is_negative ? -value : value);
  return true;
}

static size_t
jz_skip_digits(const char* text, size_t i)
{
  while (jz_is_digit(text[i])) {
    ++i;
  }

  return i;
}

bool
jz_text_to_float(const char* text, size_t length, float* out)
{
  /* strtof also accepts spaces, hexadecimal numbers, `inf` and `nan` */
  size_t start = text[0] == '-';
  size_t i = jz_skip_digits(text, start);
  bool ok = i > start;
  if (ok && text[i] == '.') {
    start = i + 1;
    i = jz_skip_digits(text, start);
    ok = i > start;
  }
  if (ok && (text[i] == 'e' || text[i] == 'E')) {
    start = i + 1;
    start += text[start] == '-' || text[start] == '+';
    i = jz_skip_digits(text, start);
    ok = i > start;
  }
  if (!ok || i != length) {
    return false;
  }

  *out = strtof(text, NULL);
  return isfinite(*out);
}

static bool
jz_array_reserve(jz_array_object* array, size_t extra)
{
  if (extra > (size_t)INT32_MAX - array->count) {
    return false;
  }

  size_t needed = array->count + extra;
  if (needed <= array->capacity) {
    return true;
  }

  bool is_first = array->items == array->first;
  jz_value* items = jz_grow(is_first ? NULL : array->items, &array->capacity,
                            needed, sizeof(*items));
  if (!items) {
    return false;
  }

  if (is_first) {
    memcpy(items, array->first, array->count * sizeof(*items));
  }
  array->items = items;
  return true;
}

bool
jz_array_new(size_t capacity, jz_value* out)
{
  if (capacity < JZ_ARRAY_CAPACITY_MIN) {
    capacity = JZ_ARRAY_CAPACITY_MIN;
  }
  if (capacity > INT32_MAX
      || capacity > (SIZE_MAX - sizeof(jz_array_object)) / sizeof(jz_value)) {
    return false;
  }

  size_t size = sizeof(jz_array_object) + capacity * sizeof(jz_value);
  jz_array_object* array = jz_object_new(size, JZ_TAG_ARRAY, out);
  if (!array) {
    return false;
  }

  array->count = 0;
  array->capacity = capacity;
  array->items = array->first;
  return true;
}

static void
jz_array_copy_items(jz_array_object* array, const jz_array_object* other)
{
  for (size_t i = 0; i < other->count; ++i) {
    array->items[array->count + i] = jz_value_copy(other->items[i]);
  }
  array->count += other->count;
}

bool
jz_array_make_unique(jz_value* value, size_t extra)
{
  jz_array_object* array = jz_value_array(*value);
  if (array->object.count == 1) {
    return jz_array_reserve(array, extra);
  }

  jz_value copy;
  if (extra > SIZE_MAX - array->count
      || !jz_array_new(array->count + extra, &copy)) {
    return false;
  }

  jz_array_copy_items(jz_value_array(copy), array);
  jz_value_clear(value);
  *value = copy;
  return true;
}

bool
jz_array_append(jz_value* value, jz_value item)
{
  if (!jz_array_make_unique(value, 1)) {
    return false;
  }

  jz_array_object* array = jz_value_array(*value);
  array->items[array->count++] = item;
  return true;
}

bool
jz_array_extend(jz_value* value, jz_value other)
{
  if (!jz_array_make_unique(value, jz_value_array(other)->count)) {
    return false;
  }

  jz_array_copy_items(jz_value_array(*value), jz_value_array(other));
  return true;
}

bool
jz_array_slice(jz_value* value, int32_t start, int32_t end)
{
  jz_array_object* array = jz_value_array(*value);
  size_t from;
  size_t to;
  jz_clamp_range(array->count, start, end, &from, &to);
  if (from == 0 && to == array->count) {
    return true;
  }

  if (array->object.count == 1) {
    for (size_t i = 0; i < array->count; ++i) {
      if (i < from || i >= to) {
        jz_value_clear(&array->items[i]);
      }
    }
    if (from > 0) {
      memmove(array->items, array->items + from, (to - from) * sizeof(jz_value));
    }
    array->count = to - from;
    return true;
  }

  jz_value part;
  if (!jz_array_new(to - from, &part)) {
    return false;
  }
  jz_array_object* copy = jz_value_array(part);
  for (size_t i = from; i < to; ++i) {
    copy->items[copy->count++] = jz_value_copy(array->items[i]);
  }
  jz_value_clear(value);
  *value = part;
  return true;
}

static uint32_t
jz_value_hash(jz_value key)
{
  if (key.tag == JZ_TAG_STRING) {
    jz_string_object* string = jz_value_string(key);
    if (string->hash) {
      return string->hash;
    }
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < string->length; ++i) {
      hash = (hash ^ (unsigned char)string->data[i]) * 16777619u;
    }
    string->hash = hash;
    return hash;
  }

  uint32_t hash = key.tag == JZ_TAG_ENUM ? jz_value_enum_index(key)
                : key.tag == JZ_TAG_BOOL ? key.boolean
                                         : (uint32_t)key.i32;
  hash = (hash ^ (hash >> 16)) * 0x45d9f3bu;
  return hash ^ (hash >> 16);
}

static bool
jz_key_equal(jz_value a, jz_value b)
{
  switch (a.tag) {
    case JZ_TAG_STRING:
      return jz_string_equal(a, b);
    case JZ_TAG_ENUM:
      return jz_value_same(a, b);
    case JZ_TAG_BOOL:
      return a.boolean == b.boolean;
    default:
      return a.i32 == b.i32;
  }
}

static uint32_t*
jz_dict_find(const jz_dict_object* dict, jz_value key, uint32_t hash)
{
  size_t mask = dict->slot_count - 1;
  for (size_t i = hash & mask;; i = (i + 1) & mask) {
    uint32_t* slot = &dict->slots[i];
    if (*slot == 0) {
      return slot;
    }

    const jz_dict_entry* entry = &dict->entries[*slot - 1];
    if (entry->hash == hash && jz_key_equal(entry->key, key)) {
      return slot;
    }
  }
}

static bool
jz_dict_reserve(jz_dict_object* dict, size_t needed)
{
  if (needed <= dict->capacity) {
    return true;
  }

  size_t capacity = dict->capacity ? dict->capacity : 4;
  while (capacity < needed) {
    capacity *= 2;
  }

  if (capacity > INT32_MAX || capacity > SIZE_MAX / sizeof(jz_dict_entry)) {
    return false;
  }

  size_t slot_count = capacity * 2;
  uint32_t* slots = calloc(slot_count, sizeof(*slots));
  if (!slots) {
    return false;
  }

  jz_dict_entry* entries =
    realloc(dict->entries, capacity * sizeof(*entries));
  if (!entries) {
    free(slots);
    return false;
  }

  free(dict->slots);
  dict->entries = entries;
  dict->capacity = capacity;
  dict->slots = slots;
  dict->slot_count = slot_count;

  for (size_t i = 0; i < dict->count; ++i) {
    *jz_dict_find(dict, entries[i].key, entries[i].hash) = (uint32_t)i + 1;
  }

  return true;
}

bool
jz_dict_new(jz_value* out)
{
  jz_dict_object* dict = jz_object_new(sizeof(*dict), JZ_TAG_DICT, out);
  if (!dict) {
    return false;
  }

  dict->count = 0;
  dict->capacity = 0;
  dict->entries = NULL;
  dict->slots = NULL;
  dict->slot_count = 0;
  return true;
}

static bool
jz_dict_copy(const jz_dict_object* dict, jz_value* out)
{
  jz_value value;
  if (!jz_dict_new(&value)) {
    return false;
  }

  if (dict->count > 0) {
    jz_dict_object* copy = jz_value_dict(value);
    copy->entries = malloc(dict->capacity * sizeof(*copy->entries));
    copy->slots = malloc(dict->slot_count * sizeof(*copy->slots));
    if (!copy->entries || !copy->slots) {
      jz_value_clear(&value);
      return false;
    }

    copy->capacity = dict->capacity;
    copy->slot_count = dict->slot_count;
    memcpy(copy->slots, dict->slots, dict->slot_count * sizeof(*copy->slots));
    memcpy(copy->entries, dict->entries,
           dict->count * sizeof(*copy->entries));
    for (size_t i = 0; i < dict->count; ++i) {
      jz_value_copy(dict->entries[i].key);
      jz_value_copy(dict->entries[i].value);
    }
    copy->count = dict->count;
  }

  *out = value;
  return true;
}

static bool
jz_dict_make_unique(jz_value* value)
{
  const jz_dict_object* dict = jz_value_dict(*value);
  if (dict->object.count == 1) {
    return true;
  }

  jz_value copy;
  if (!jz_dict_copy(dict, &copy)) {
    return false;
  }

  jz_value_clear(value);
  *value = copy;
  return true;
}

bool
jz_dict_set(jz_value* value, jz_value key, jz_value item)
{
  if (!jz_dict_make_unique(value)) {
    return false;
  }

  jz_dict_object* dict = jz_value_dict(*value);
  if (!jz_dict_reserve(dict, dict->count + 1)) {
    return false;
  }

  uint32_t hash = jz_value_hash(key);
  uint32_t* slot = jz_dict_find(dict, key, hash);
  if (*slot) {
    jz_dict_entry* entry = &dict->entries[*slot - 1];
    jz_value_clear(&key);
    jz_value_clear(&entry->value);
    entry->value = item;
    return true;
  }

  dict->entries[dict->count++] = (jz_dict_entry){
    .hash = hash,
    .key = key,
    .value = item,
  };
  *slot = (uint32_t)dict->count;
  return true;
}

bool
jz_dict_extend(jz_value* value, jz_value other)
{
  const jz_dict_object* source = jz_value_dict(other);
  for (size_t i = 0; i < source->count; ++i) {
    jz_value key = jz_value_copy(source->entries[i].key);
    jz_value item = jz_value_copy(source->entries[i].value);
    if (!jz_dict_set(value, key, item)) {
      jz_value_clear(&key);
      jz_value_clear(&item);
      return false;
    }
  }

  return true;
}

bool
jz_dict_remove(jz_value* value, jz_value key)
{
  if (jz_value_dict(*value)->count == 0
      || *jz_dict_find(jz_value_dict(*value), key, jz_value_hash(key)) == 0) {
    return true;
  }
  if (!jz_dict_make_unique(value)) {
    return false;
  }

  jz_dict_object* dict = jz_value_dict(*value);
  size_t index = *jz_dict_find(dict, key, jz_value_hash(key)) - 1;
  jz_dict_entry removed = dict->entries[index];
  --dict->count;
  memmove(dict->entries + index, dict->entries + index + 1,
          (dict->count - index) * sizeof(*dict->entries));

  /* Without tombstones, every key has to find its place again */
  memset(dict->slots, 0, dict->slot_count * sizeof(*dict->slots));
  for (size_t i = 0; i < dict->count; ++i) {
    const jz_dict_entry* entry = &dict->entries[i];
    *jz_dict_find(dict, entry->key, entry->hash) = (uint32_t)i + 1;
  }

  jz_value_clear(&removed.key);
  jz_value_clear(&removed.value);
  return true;
}

const jz_value*
jz_dict_get(jz_value value, jz_value key)
{
  const jz_dict_object* dict = jz_value_dict(value);
  if (dict->count == 0) {
    return NULL;
  }

  uint32_t slot = *jz_dict_find(dict, key, jz_value_hash(key));
  return slot ? &dict->entries[slot - 1].value : NULL;
}

bool
jz_closure_new(const jz_function* function, jz_value* captures, jz_value* out)
{
  size_t count = function->capture_count;
  size_t size = sizeof(jz_closure_object) + count * sizeof(jz_value);
  jz_value value;
  jz_closure_object* closure = jz_object_new(size, JZ_TAG_CLOSURE, &value);
  if (!closure) {
    return false;
  }

  closure->function = function;
  closure->count = count;
  for (size_t i = 0; i < count; ++i) {
    closure->captures[i] = jz_value_take(&captures[i]);
  }

  *out = value;
  return true;
}

bool
jz_variant_new(const jz_enum_member* member, jz_value* out)
{
  size_t size = member->values.count * sizeof(jz_value);
  jz_variant_object* variant =
    jz_object_new(sizeof(*variant) + size, JZ_TAG_VARIANT, out);
  if (!variant) {
    return false;
  }

  variant->member = member;
  for (size_t i = 0; i < member->values.count; ++i) {
    variant->values[i] = (jz_value){.tag = JZ_TAG_UNSET};
  }

  return true;
}

bool
jz_variant_make(const jz_enum_member* member, jz_value* values, jz_value* out)
{
  jz_value value;
  if (!jz_variant_new(member, &value)) {
    return false;
  }

  for (size_t i = 0; i < member->values.count; ++i) {
    jz_value_variant(value)->values[i] = jz_value_take(&values[i]);
  }

  *out = value;
  return true;
}

void
jz_variant_unpack(jz_value* value, jz_value* values)
{
  jz_variant_object* variant = jz_value_variant(*value);
  size_t count = variant->member->values.count;
  value->tag = JZ_TAG_NULL;
  if (variant->object.count == 1) {
    memcpy(values, variant->values, count * sizeof(*values));
    free(variant);
    return;
  }

  --variant->object.count;
  for (size_t i = 0; i < count; ++i) {
    values[i] = jz_value_copy(variant->values[i]);
  }
}

bool
jz_variant_make_unique(jz_value* value)
{
  const jz_variant_object* variant = jz_value_variant(*value);
  if (variant->object.count == 1) {
    return true;
  }

  jz_value copy;
  if (!jz_variant_new(variant->member, &copy)) {
    return false;
  }

  for (size_t i = 0; i < variant->member->values.count; ++i) {
    jz_value_variant(copy)->values[i] = jz_value_copy(variant->values[i]);
  }

  jz_value_clear(value);
  *value = copy;
  return true;
}

bool
jz_struct_new(const jz_struct_info* info, jz_value* out)
{
  size_t size = sizeof(jz_struct_object)
              + info->fields.count * sizeof(jz_value);
  jz_struct_object* instance = jz_instance_new(size, info, out);
  if (!instance) {
    return false;
  }

  for (size_t i = 0; i < info->fields.count; ++i) {
    instance->fields[i] = (jz_value){.tag = JZ_TAG_UNSET};
  }

  return true;
}

bool
jz_struct_make(const jz_struct_info* info, jz_value* fields, jz_value* out)
{
  size_t size = info->fields.count * sizeof(jz_value);
  jz_struct_object* instance =
    jz_instance_new(sizeof(jz_struct_object) + size, info, out);
  if (!instance) {
    return false;
  }

  for (size_t i = 0; i < info->fields.count; ++i) {
    instance->fields[i] = jz_value_take(&fields[i]);
  }

  return true;
}

bool
jz_struct_make_unique(jz_value* value)
{
  const jz_struct_object* instance = jz_value_struct(*value);
  if (instance->base.object.count == 1) {
    return true;
  }

  jz_value copy;
  if (!jz_struct_new(instance->base.info, &copy)) {
    return false;
  }

  for (size_t i = 0; i < instance->base.info->fields.count; ++i) {
    jz_value_struct(copy)->fields[i] = jz_value_copy(instance->fields[i]);
  }

  jz_value_clear(value);
  *value = copy;
  return true;
}

/* Moves `values` to the end of what it reads */
static bool
jz_struct_box_from(const jz_struct_info* info,
                   const jz_value** values,
                   jz_value* out)
{
  jz_value value;
  if (!jz_struct_new(info, &value)) {
    return false;
  }

  jz_struct_object* object = jz_value_struct(value);
  for (size_t i = 0; i < info->fields.count; ++i) {
    const jz_type* type = info->fields.items[i].type;
    if (!jz_type_is_flat(type)) {
      object->fields[i] = *(*values)++;
    } else if (!jz_struct_box_from(type->struct_info, values,
                                   &object->fields[i])) {
      jz_value_clear(&value);
      return false;
    }
  }

  *out = value;
  return true;
}

bool
jz_struct_box(const jz_struct_info* info,
              const jz_value* values,
              jz_value* out)
{
  return jz_struct_box_from(info, &values, out);
}

void
jz_struct_unbox(jz_value value, jz_value* values)
{
  const jz_struct_object* object = jz_value_struct(value);
  const jz_field_list fields = object->base.info->fields;
  for (size_t i = 0; i < fields.count; ++i) {
    const jz_type* type = fields.items[i].type;
    if (jz_type_is_flat(type)) {
      jz_struct_unbox(object->fields[i], values);
    } else {
      *values = object->fields[i];
    }
    values += jz_type_width(type);
  }
}

bool
jz_external_new(const jz_struct_info* info,
                void* pointer,
                void* owner,
                void (*release)(void* pointer),
                jz_value* out)
{
  jz_external_object* external =
    jz_instance_new(sizeof(*external), info, out);
  if (!external) {
    return false;
  }

  external->pointer = pointer;
  external->owner = owner;
  external->release = release;
  return true;
}

static bool
jz_value_equal_at(jz_value a, jz_value b, bool* equal, int depth);

static bool
jz_values_equal_at(const jz_value* left,
                   const jz_value* right,
                   size_t count,
                   bool* equal,
                   int depth)
{
  *equal = true;
  for (size_t i = 0; i < count && *equal; ++i) {
    if (!jz_value_equal_at(left[i], right[i], equal, depth)) {
      return false;
    }
  }

  return true;
}

static bool
jz_value_equal_at(jz_value a, jz_value b, bool* equal, int depth)
{
  *equal = false;
  if (depth > JZ_VALUE_MAX_DEPTH) {
    return false;
  }

  if (a.tag != b.tag) {
    return true;
  }

  /* NaN differs from itself, which inline structs in registers always notice */
  bool is_plain = a.tag == JZ_TAG_STRUCT && jz_value_instance(a)->info->is_plain;
  if (jz_value_is_object(a) && !is_plain && jz_value_same(a, b)) {
    *equal = true;
    return true;
  }

  switch (a.tag) {
    case JZ_TAG_FLOAT:
      *equal = a.f32 == b.f32;
      return true;
    case JZ_TAG_FUNCTION:
      *equal = jz_value_same(a, b);
      return true;
    case JZ_TAG_BOOL:
    case JZ_TAG_INT:
    case JZ_TAG_ENUM:
    case JZ_TAG_STRING:
      *equal = jz_key_equal(a, b);
      return true;
    case JZ_TAG_ARRAY: {
      const jz_array_object* left = jz_value_array(a);
      const jz_array_object* right = jz_value_array(b);
      return left->count != right->count
          || jz_values_equal_at(left->items, right->items, left->count,
                                equal, depth + 1);
    }
    case JZ_TAG_DICT: {
      const jz_dict_object* left = jz_value_dict(a);
      if (left->count != jz_value_dict(b)->count) {
        return true;
      }
      for (size_t i = 0; i < left->count; ++i) {
        const jz_value* other = jz_dict_get(b, left->entries[i].key);
        if (!other) {
          *equal = false;
          return true;
        }
        if (!jz_value_equal_at(left->entries[i].value, *other,
                               equal, depth + 1)) {
          return false;
        }
        if (!*equal) {
          return true;
        }
      }
      *equal = true;
      return true;
    }
    case JZ_TAG_CLOSURE: {
      const jz_closure_object* left = jz_value_closure(a);
      const jz_closure_object* right = jz_value_closure(b);
      return left->function != right->function
          || jz_values_equal_at(left->captures, right->captures, left->count,
                                equal, depth + 1);
    }
    case JZ_TAG_VARIANT: {
      const jz_variant_object* left = jz_value_variant(a);
      const jz_variant_object* right = jz_value_variant(b);
      return left->member != right->member
          || jz_values_equal_at(left->values, right->values,
                                left->member->values.count, equal, depth + 1);
    }
    case JZ_TAG_STRUCT: {
      const jz_struct_info* info = jz_value_instance(a)->info;
      if (info != jz_value_instance(b)->info) {
        return true;
      }
      if (info->kind == JZ_STRUCT_EXTERNAL) {
        *equal =
          jz_value_external(a)->pointer == jz_value_external(b)->pointer;
        return true;
      }
      return jz_values_equal_at(jz_value_struct(a)->fields,
                                jz_value_struct(b)->fields, info->fields.count,
                                equal, depth + 1);
    }
    default:
      *equal = true;
      return true;
  }
}

bool
jz_value_equal(jz_value a, jz_value b, bool* equal)
{
  return jz_value_equal_at(a, b, equal, 0);
}

/* The types of the values were checked when they were set */
static bool
jz_values_are_set(const jz_value* values, size_t count)
{
  for (size_t i = 0; i < count; ++i) {
    if (values[i].tag == JZ_TAG_UNSET) {
      return false;
    }
  }

  return true;
}

static bool
jz_value_fits_in(jz_value value,
                 const jz_type* type,
                 const jz_type_scope* scope,
                 int depth)
{
  if (depth > JZ_VALUE_MAX_DEPTH) {
    return false;
  }

  type = jz_type_resolve(type, &scope);
  switch (type->kind) {
    case JZ_TYPE_VOID:
    case JZ_TYPE_NULL:
      return value.tag == JZ_TAG_NULL;
    case JZ_TYPE_BOOL:
      return value.tag == JZ_TAG_BOOL;
    case JZ_TYPE_INT:
      return value.tag == JZ_TAG_INT;
    case JZ_TYPE_FLOAT:
      return value.tag == JZ_TAG_FLOAT;
    case JZ_TYPE_STRING:
      return value.tag == JZ_TAG_STRING;
    case JZ_TYPE_PARAM: /* Only the whole enum has the type, which comes later */
      return value.tag != JZ_TAG_UNSET;
    case JZ_TYPE_OPTIONAL:
      return value.tag == JZ_TAG_NULL
          || jz_value_fits_in(value, type->element, scope, depth);
    case JZ_TYPE_ENUM: {
      if ((value.tag != JZ_TAG_ENUM && value.tag != JZ_TAG_VARIANT)
          || jz_value_enum(value)->info != type->enum_info) {
        return false;
      }
      if (value.tag == JZ_TAG_ENUM) {
        return true;
      }
      const jz_field_list fields = jz_value_enum(value)->values;
      const jz_value* values = jz_value_variant(value)->values;
      if (type->enum_args.count == 0) {
        return jz_values_are_set(values, fields.count);
      }
      const jz_type_scope inner = {type->enum_args, scope};
      for (size_t i = 0; i < fields.count; ++i) {
        if (!jz_value_fits_in(values[i], fields.items[i].type, &inner,
                              depth + 1)) {
          return false;
        }
      }
      return true;
    }
    case JZ_TYPE_FUNCTION:
      return (value.tag == JZ_TAG_FUNCTION || value.tag == JZ_TAG_CLOSURE)
          && jz_type_matches(jz_value_function(value)->type, type, scope);
    case JZ_TYPE_ARRAY: {
      if (value.tag != JZ_TAG_ARRAY) {
        return false;
      }
      const jz_array_object* array = jz_value_array(value);
      for (size_t i = 0; i < array->count; ++i) {
        if (!jz_value_fits_in(array->items[i], type->element, scope,
                              depth + 1)) {
          return false;
        }
      }
      return true;
    }
    case JZ_TYPE_DICT: {
      if (value.tag != JZ_TAG_DICT) {
        return false;
      }
      const jz_dict_object* dict = jz_value_dict(value);
      for (size_t i = 0; i < dict->count; ++i) {
        const jz_dict_entry* entry = &dict->entries[i];
        if (!jz_value_fits_in(entry->key, type->dict.key, scope, depth + 1)
            || !jz_value_fits_in(entry->value, type->dict.value, scope,
                                 depth + 1)) {
          return false;
        }
      }
      return true;
    }
    case JZ_TYPE_STRUCT: {
      if (value.tag != JZ_TAG_STRUCT) {
        return false;
      }
      const jz_instance* base = jz_value_instance(value);
      if (!base || base->info != type->struct_info) {
        return false;
      }
      return jz_values_are_set(((const jz_struct_object*)base)->fields,
                               base->info->fields.count);
    }
    default:
      return false;
  }
}

bool
jz_value_fits(jz_value value, const jz_type* type)
{
  return jz_value_fits_in(value, type, NULL, 0);
}

static bool
jz_string_format(jz_value* out, const char* fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  int length = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);

  jz_string_object* string =
    length < 0 ? NULL : jz_string_new((size_t)length, out);
  if (!string) {
    return false;
  }

  va_start(ap, fmt);
  vsnprintf(string->data, string->length + 1, fmt, ap);
  va_end(ap);
  return true;
}

static bool
jz_int_to_string(int32_t value, jz_value* out)
{
  char text[12];
  char* end = text + sizeof(text);
  char* start = end;
  uint32_t rest = value < 0 ? 0 - (uint32_t)value : (uint32_t)value;
  do {
    *--start = (char)('0' + rest % 10);
    rest /= 10;
  } while (rest > 0);
  if (value < 0) {
    *--start = '-';
  }

  return jz_new_string(start, (size_t)(end - start), out);
}

/* The shortest text that reads back as the same number */
static bool
jz_float_to_string(float value, jz_value* out)
{
  if (isnan(value)) {
    return jz_new_string("nan", 3, out); /* C can also give it a sign */
  }

  char text[32];
  for (int digits = 6; digits <= 9; ++digits) {
    snprintf(text, sizeof(text), "%.*g", digits, value);
    if (strtof(text, NULL) == value) {
      break;
    }
  }

  size_t length = strlen(text);
  if (!strpbrk(text, ".en")) {
    memcpy(text + length, ".0", 2);
    length += 2;
  }
  return jz_new_string(text, length, out);
}

bool
jz_value_to_string(jz_value value, jz_value* out)
{
  switch (value.tag) {
    case JZ_TAG_BOOL:
      return jz_string_format(out, "%s", value.boolean ? "true" : "false");
    case JZ_TAG_INT:
      return jz_int_to_string(value.i32, out);
    case JZ_TAG_FLOAT:
      return jz_float_to_string(value.f32, out);
    case JZ_TAG_ENUM: {
      const jz_enum_member* member = jz_value_enum(value);
      return jz_string_format(out, "%s.%s", member->info->name.text,
                              member->name.text);
    }
    case JZ_TAG_FUNCTION:
    case JZ_TAG_CLOSURE:
      return jz_string_format(out, "<function %s>",
                              jz_value_function(value)->name);
    case JZ_TAG_STRING:
      *out = jz_value_copy(value);
      return true;
    case JZ_TAG_STRUCT: {
      const jz_struct_info* info = jz_value_instance(value)->info;
      if (info->kind == JZ_STRUCT_EXTERNAL) {
        return jz_string_format(out, "<%s>", info->name.text);
      }
      return jz_value_json_string(value, JZ_JSON_COMPACT, out);
    }
    case JZ_TAG_ARRAY:
    case JZ_TAG_DICT:
    case JZ_TAG_VARIANT:
      return jz_value_json_string(value, JZ_JSON_COMPACT, out);
    default:
      return jz_string_format(out, "null");
  }
}

bool
jz_format_check(const char* text,
                size_t length,
                size_t value_count,
                char* error,
                size_t error_size)
{
  size_t needed = 0;
  for (size_t i = 0; i < length; ++i) {
    char c = text[i];
    if (c != '{' && c != '}') {
      continue;
    }

    char next = i + 1 < length ? text[i + 1] : 0;
    if (c == '{' && next == '}') {
      ++needed;
    } else if (c != next) {
      snprintf(error, error_size,
               c == '{' ? "Use `{}` for a value or `{{` for a brace, not a "
                          "single `{`"
                        : "Use `}}` for a brace, not a single `}`");
      return false;
    }
    ++i;
  }

  if (needed != value_count) {
    snprintf(error, error_size,
             "The text needs %zu argument%s for its `{}`, not %zu", needed,
             needed == 1 ? "" : "s", value_count);
    return false;
  }

  return true;
}

bool
jz_value_format(jz_value text, const jz_array_object* values, jz_value* out)
{
  const jz_string_object* string = jz_value_string(text);
  const char* data = string->data;
  if (!jz_new_string("", 0, out)) {
    return false;
  }

  size_t start = 0;
  size_t used = 0;
  for (size_t i = 0; i < string->length; ++i) {
    if (data[i] != '{' && data[i] != '}') {
      continue;
    }

    /* A doubled brace keeps its first half */
    bool is_value = data[i] != data[i + 1];
    if (!jz_string_extend(out, data + start, i - start + !is_value)) {
      return false;
    }
    if (is_value) {
      jz_value item;
      if (!jz_value_to_string(values->items[used++], &item)) {
        return false;
      }
      bool ok = jz_string_append(out, item);
      jz_value_clear(&item);
      if (!ok) {
        return false;
      }
    }
    start = ++i + 1;
  }

  return jz_string_extend(out, data + start, string->length - start);
}

bool
jz_value_print(FILE* stream, jz_value value, const char* end)
{
  jz_value text;
  if (!jz_value_to_string(value, &text)) {
    return false;
  }

  jz_value tail;
  bool ok = !*end;
  if (!ok && jz_new_string(end, strlen(end), &tail)) {
    ok = jz_string_append(&text, tail);
    jz_value_clear(&tail);
  }

  const jz_string_object* string = jz_value_string(text);
  ok = ok
    && fwrite(string->data, 1, string->length, stream) == string->length;
  jz_value_clear(&text);
  return ok;
}
