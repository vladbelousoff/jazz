#include "jz_debug.h"

#include "jz_bytecode.h"
#include "jz_memory.h"
#include "jz_report.h"
#include "jz_socket.h"
#include "jz_system.h"
#include "jz_utf8.h"
#include "jz_util.h"
#include "jz_value.h"

#include <yyjson.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* How many statements can run before it looks for messages */
#define JZ_DEBUG_INTERVAL 1024

#define JZ_DEBUG_HEADER_MAX  1024
#define JZ_DEBUG_MESSAGE_MAX ((size_t)1 << 20)

/* For editors that don't ask for a part of a large array */
#define JZ_DEBUG_CHILDREN_MAX 1000

#define JZ_DEBUG_NESTED_MAX 16

/* There is only one, and zero isn't allowed */
#define JZ_DEBUG_THREAD 1

typedef struct jz_breakpoint
{
  int id;
  char* path;
  uint32_t wanted;
  uint32_t line; /* Where the next statement starts, or zero without one */
  struct jz_breakpoint* next;
} jz_breakpoint;

typedef enum
{
  JZ_STEP_NONE,
  JZ_STEP_ENTRY,
  JZ_STEP_PAUSE,
  JZ_STEP_IN,
  JZ_STEP_OVER,
  JZ_STEP_OUT,
} jz_step;

typedef enum
{
  JZ_REF_LOCALS,
  JZ_REF_GLOBALS,
  JZ_REF_VALUE,
} jz_ref_kind;

/* What the editor can expand, until the script goes on */
typedef struct
{
  jz_ref_kind kind;
  size_t frame;
  jz_value value; /* Counted */
} jz_debug_ref;

struct jz_debugger
{
  jz_vm* vm;
  jz_socket server;
  jz_socket client;
  char* input;
  size_t input_count;
  size_t input_capacity;
  int sequence;

  bool is_ready;  /* The editor has set its breakpoints */
  bool is_ending; /* It wants the script to stop */
  bool stops_at_errors;
  uint32_t first_line;
  /* For an editor that has the files somewhere else */
  char* local_root;
  char* remote_root;

  jz_breakpoint* breakpoints;
  int breakpoint_count; /* Ever, for the ids */
  uint32_t countdown;
  jz_step step;
  size_t step_depth;

  /* Only while the script stands still */
  const jz_frame* frames;
  size_t frame_count;
  bool is_paused;
  jz_debug_ref* refs;
  size_t ref_count;
  size_t ref_capacity;
};

typedef struct
{
  yyjson_mut_doc* doc;
  yyjson_mut_val* body;
  const char* error; /* NULL if it worked */
} jz_debug_answer;

/* Ends with dots if the value is too long */
typedef struct
{
  size_t count;
  char data[1024];
} jz_debug_text;

/* Connection */

static void
jz_debug_mark(jz_debugger* debugger);

static void
jz_debug_drop_client(jz_debugger* debugger);

static void
jz_debug_free_breakpoints(jz_debugger* debugger, const char* path);

/* Takes over the document */
static void
jz_debug_send(jz_debugger* debugger, yyjson_mut_doc* doc, yyjson_mut_val* root)
{
  yyjson_mut_obj_add_int(doc, root, "seq", ++debugger->sequence);
  yyjson_mut_doc_set_root(doc, root);
  size_t length;
  char* text =
    yyjson_mut_write(doc, YYJSON_WRITE_ALLOW_INVALID_UNICODE, &length);
  yyjson_mut_doc_free(doc);

  char header[64];
  int header_length =
    snprintf(header, sizeof(header), "Content-Length: %zu\r\n\r\n", length);
  bool ok = text
         && jz_socket_write(debugger->client, header, (size_t)header_length)
         && jz_socket_write(debugger->client, text, length);
  free(text);
  if (!ok) {
    jz_debug_drop_client(debugger);
  }
}

static jz_debug_answer
jz_debug_answer_new(void)
{
  yyjson_mut_doc* doc = yyjson_mut_doc_new(NULL);
  return (jz_debug_answer){.doc = doc, .body = yyjson_mut_obj(doc)};
}

static void
jz_debug_send_event(jz_debugger* debugger,
                    const char* name,
                    jz_debug_answer event)
{
  if (debugger->client == JZ_SOCKET_NONE) {
    yyjson_mut_doc_free(event.doc);
    return;
  }

  yyjson_mut_val* root = yyjson_mut_obj(event.doc);
  yyjson_mut_obj_add_str(event.doc, root, "type", "event");
  yyjson_mut_obj_add_str(event.doc, root, "event", name);
  yyjson_mut_obj_add_val(event.doc, root, "body", event.body);
  jz_debug_send(debugger, event.doc, root);
}

static void
jz_debug_release_refs(jz_debugger* debugger)
{
  for (size_t i = 0; i < debugger->ref_count; ++i) {
    jz_value_clear(&debugger->refs[i].value);
  }
  debugger->ref_count = 0;
}

/* The script goes on without an editor, and another one can connect */
static void
jz_debug_drop_client(jz_debugger* debugger)
{
  jz_socket_close(debugger->client);
  debugger->client = JZ_SOCKET_NONE;
  debugger->input_count = 0;
  debugger->is_ready = false;
  debugger->is_paused = false;
  debugger->step = JZ_STEP_NONE;
  free(debugger->local_root);
  free(debugger->remote_root);
  debugger->local_root = NULL;
  debugger->remote_root = NULL;
  jz_debug_free_breakpoints(debugger, NULL);
  jz_debug_mark(debugger);
}

static void
jz_debug_handle(jz_debugger* debugger, yyjson_val* message);

/* Only these headers, because browsers send requests to any port, with others */
static bool
jz_debug_read_header(const char* header, size_t size, size_t* length)
{
  static const char length_name[] = "Content-Length: ";
  static const char type_name[] = "Content-Type: ";
  const char* end = header + size;
  bool has_length = false;
  while (header < end) {
    const char* line_end = memchr(header, '\r', (size_t)(end - header));
    if (!line_end) {
      return false;
    }
    size_t line = (size_t)(line_end - header);
    size_t name = sizeof(length_name) - 1;
    if (line > name && memcmp(header, length_name, name) == 0) {
      *length = 0;
      for (const char* c = header + name; c < line_end; ++c) {
        if (*c < '0' || *c > '9' || *length > JZ_DEBUG_MESSAGE_MAX) {
          return false;
        }
        *length = *length * 10 + (size_t)(*c - '0');
      }
      has_length = true;
    } else if (line < sizeof(type_name) - 1
               || memcmp(header, type_name, sizeof(type_name) - 1) != 0) {
      return false;
    }
    header = line_end + 2;
  }

  return has_length && *length <= JZ_DEBUG_MESSAGE_MAX;
}

/* Returns false when the next message isn't complete */
static bool
jz_debug_next_message(jz_debugger* debugger)
{
  size_t header = 0;
  size_t count = debugger->input_count;
  const char* input = debugger->input;
  while (header + 4 <= count && memcmp(input + header, "\r\n\r\n", 4) != 0) {
    ++header;
  }
  if (header + 4 > count) {
    if (count > JZ_DEBUG_HEADER_MAX) {
      jz_debug_drop_client(debugger);
    }
    return false;
  }

  size_t length;
  if (!jz_debug_read_header(input, header + 2, &length)) {
    jz_debug_drop_client(debugger);
    return false;
  }
  size_t size = header + 4 + length;
  if (count < size) {
    return false;
  }

  yyjson_doc* doc = yyjson_read(input + header + 4, length, 0);
  memmove(debugger->input, input + size, count - size);
  debugger->input_count -= size;
  if (doc) {
    jz_debug_handle(debugger, yyjson_doc_get_root(doc));
  } else {
    jz_debug_drop_client(debugger);
  }
  yyjson_doc_free(doc);
  return debugger->client != JZ_SOCKET_NONE;
}

/* Returns false if nothing happened in time, which is forever with -1 */
static bool
jz_debug_poll(jz_debugger* debugger, int milliseconds)
{
  if (debugger->client == JZ_SOCKET_NONE) {
    if (!jz_socket_wait(debugger->server, milliseconds)) {
      return false;
    }
    debugger->client = jz_socket_accept(debugger->server);
    debugger->sequence = 0;
    debugger->first_line = 1;
    debugger->stops_at_errors = true;
    return true;
  }

  if (!jz_socket_wait(debugger->client, milliseconds)) {
    return false;
  }

  const size_t chunk = 4096;
  size_t count = debugger->input_count;
  char* input =
    jz_grow(debugger->input, &debugger->input_capacity, count + chunk, 1);
  size_t size = 0;
  if (input) {
    debugger->input = input;
    size = jz_socket_read(debugger->client, input + count, chunk);
  }
  if (size == 0) {
    jz_debug_drop_client(debugger);
    return true;
  }

  debugger->input_count += size;
  while (jz_debug_next_message(debugger)) {
  }
  return true;
}

/* Paths and breakpoints */

static bool
jz_debug_same_char(char a, char b)
{
#ifdef _WIN32
  a = a == '/' ? '\\' : a >= 'A' && a <= 'Z' ? (char)(a - 'A' + 'a')
                                             : a;
  b = b == '/' ? '\\' : b >= 'A' && b <= 'Z' ? (char)(b - 'A' + 'a')
                                             : b;
#endif
  return a == b;
}

static bool
jz_debug_same_path(const char* a, const char* b)
{
  while (*a && jz_debug_same_char(*a, *b)) {
    ++a;
    ++b;
  }
  return !*a && !*b;
}

static char*
jz_debug_copy(const char* text)
{
  size_t size = strlen(text) + 1;
  char* copy = malloc(size);
  if (copy) {
    memcpy(copy, text, size);
  }
  return copy;
}

/* Puts one root in the place of the other, and uses the slashes of that system */
static void
jz_debug_map_path(const char* path,
                  const char* from,
                  const char* to,
                  char* buffer,
                  size_t size)
{
  size_t length = 0;
  while (from && to && from[length]
         && jz_debug_same_char(from[length], path[length])) {
    ++length;
  }
  const char* rest = path + length;
  if (!from || !to || from[length] || (*rest && *rest != '/' && *rest != '\\')) {
    jz_utf8_format(buffer, size, "%s", path);
    return;
  }

  size_t start = jz_utf8_format(buffer, size, "%s", to);
  jz_utf8_format(buffer + start, size - start, "%s", rest);
  bool is_windows = strchr(to, '\\') != NULL;
  for (char* c = buffer + start; *c; ++c) {
    if (*c == '/' || *c == '\\') {
      *c = is_windows ? '\\' : '/';
    }
  }
}

/* Returns NULL if nobody knows where the file is */
static const char*
jz_debug_function_path(const jz_script* script, const jz_function* function)
{
  const jz_program_file* file = function->file ? script->program.files : NULL;
  while (file && strcmp(file->name, function->file) != 0) {
    file = file->next;
  }
  return file ? file->path : NULL;
}

static bool
jz_debug_is_statement(const jz_function* function, size_t index)
{
  return jz_decode_op(function->code[index]) == JZ_OP_STATEMENT;
}

/* Finds the line first, and then the code of it in every function */
static void
jz_debug_place(jz_debugger* debugger, jz_breakpoint* breakpoint, bool marks)
{
  const jz_script* script = jz_vm_scripts(debugger->vm);
  for (; script; script = script->next) {
    for (size_t i = 0; i < script->program.function_count; ++i) {
      const jz_function* function = &script->program.functions[i];
      const char* path = jz_debug_function_path(script, function);
      if (!path || !jz_debug_same_path(path, breakpoint->path)) {
        continue;
      }

      for (size_t j = 0; j < function->code_count; ++j) {
        uint32_t line = function->lines[j];
        if (!jz_debug_is_statement(function, j) || line < breakpoint->wanted) {
          continue;
        }
        if (!marks && (!breakpoint->line || line < breakpoint->line)) {
          breakpoint->line = line;
        } else if (marks && line == breakpoint->line) {
          function->code[j] = jz_encode_abc(JZ_OP_STATEMENT, 1, 0, 0);
          break;
        }
      }
    }
  }
}

static void
jz_debug_mark(jz_debugger* debugger)
{
  const jz_script* script = jz_vm_scripts(debugger->vm);
  for (; script; script = script->next) {
    for (size_t i = 0; i < script->program.function_count; ++i) {
      const jz_function* function = &script->program.functions[i];
      for (size_t j = 0; j < function->code_count; ++j) {
        if (jz_debug_is_statement(function, j)) {
          function->code[j] = JZ_OP_STATEMENT;
        }
      }
    }
  }

  jz_breakpoint* breakpoint = debugger->breakpoints;
  for (; breakpoint; breakpoint = breakpoint->next) {
    breakpoint->line = 0;
    jz_debug_place(debugger, breakpoint, false);
    jz_debug_place(debugger, breakpoint, true);
  }
}

/* All of them with NULL */
static void
jz_debug_free_breakpoints(jz_debugger* debugger, const char* path)
{
  jz_breakpoint** link = &debugger->breakpoints;
  while (*link) {
    jz_breakpoint* breakpoint = *link;
    if (!path || jz_debug_same_path(breakpoint->path, path)) {
      *link = breakpoint->next;
      free(breakpoint->path);
      free(breakpoint);
    } else {
      link = &breakpoint->next;
    }
  }
}

static uint32_t
jz_debug_line_out(const jz_debugger* debugger, uint32_t line)
{
  return line > 0 ? line - 1 + debugger->first_line : 0;
}

static void
jz_debug_describe_breakpoint(const jz_debugger* debugger,
                             yyjson_mut_doc* doc,
                             yyjson_mut_val* out,
                             const jz_breakpoint* breakpoint)
{
  yyjson_mut_obj_add_int(doc, out, "id", breakpoint->id);
  yyjson_mut_obj_add_bool(doc, out, "verified", breakpoint->line > 0);
  if (breakpoint->line > 0) {
    yyjson_mut_obj_add_uint(doc, out, "line",
                            jz_debug_line_out(debugger, breakpoint->line));
  } else {
    yyjson_mut_obj_add_str(doc, out, "message",
                           "No script that is loaded has code here");
  }
}

static void
jz_debug_on_set_breakpoints(jz_debugger* debugger,
                            yyjson_val* args,
                            jz_debug_answer* answer)
{
  const char* path =
    yyjson_get_str(yyjson_obj_get(yyjson_obj_get(args, "source"), "path"));
  if (!path) {
    answer->error = "Only files can have breakpoints";
    return;
  }

  char mapped[4096];
  char full[4096];
  jz_debug_map_path(path, debugger->local_root, debugger->remote_root, mapped,
                    sizeof(mapped));
  path = jz_system_absolute(mapped, full, sizeof(full)) ? full : mapped;
  jz_debug_free_breakpoints(debugger, path);

  jz_breakpoint** last = &debugger->breakpoints;
  while (*last) {
    last = &(*last)->next;
  }
  jz_breakpoint* first = NULL;
  size_t index;
  size_t count;
  yyjson_val* item;
  yyjson_arr_foreach(yyjson_obj_get(args, "breakpoints"), index, count, item)
  {
    jz_breakpoint* breakpoint = calloc(1, sizeof(*breakpoint));
    char* copy = jz_debug_copy(path);
    if (!breakpoint || !copy) {
      free(breakpoint);
      free(copy);
      answer->error = "Out of memory";
      return;
    }
    breakpoint->id = ++debugger->breakpoint_count;
    breakpoint->path = copy;
    breakpoint->wanted =
      (uint32_t)yyjson_get_uint(yyjson_obj_get(item, "line")) + 1
      - debugger->first_line;
    first = first ? first : breakpoint;
    *last = breakpoint;
    last = &breakpoint->next;
  }

  jz_debug_mark(debugger);
  yyjson_mut_val* list =
    yyjson_mut_obj_add_arr(answer->doc, answer->body, "breakpoints");
  for (; first; first = first->next) {
    jz_debug_describe_breakpoint(
      debugger, answer->doc, yyjson_mut_arr_add_obj(answer->doc, list), first);
  }
}

/* Values */

static bool
jz_debug_add_bytes(jz_debug_text* text, const char* bytes, size_t length)
{
  if (length > sizeof(text->data) - sizeof("...") - text->count) {
    memcpy(text->data + text->count, "...", sizeof("..."));
    return false;
  }

  memcpy(text->data + text->count, bytes, length);
  text->count += length;
  text->data[text->count] = 0;
  return true;
}

static bool
jz_debug_add(jz_debug_text* text, const char* added)
{
  return jz_debug_add_bytes(text, added, strlen(added));
}

static bool
jz_debug_add_string(jz_debug_text* text, jz_value value)
{
  const char* data = "";
  size_t length = 0;
  jz_get_string(value, &data, &length);
  bool ok = jz_debug_add(text, "\"");
  for (size_t i = 0; ok && i < length;) {
    uint32_t c;
    size_t size = jz_utf8_decode(data + i, &c);
    const char* escaped = size == 0       ? "?"
                        : data[i] == '\n' ? "\\n"
                        : data[i] == '\r' ? "\\r"
                        : data[i] == '\t' ? "\\t"
                        : data[i] == '"'  ? "\\\""
                        : data[i] == '\\' ? "\\\\"
                                          : NULL;
    ok = escaped ? jz_debug_add(text, escaped)
                 : jz_debug_add_bytes(text, data + i, size);
    i += size > 0 ? size : 1;
  }
  return ok && jz_debug_add(text, "\"");
}

/* Like in a script. Returns false when there is no more room */
static bool
jz_debug_add_value(jz_debug_text* text, jz_value value);

static bool
jz_debug_add_fields(jz_debug_text* text, jz_value value)
{
  jz_name name;
  jz_value field;
  bool ok = true;
  for (size_t i = 0; ok && jz_get_field_at(value, i, &name, &field); ++i) {
    ok = (i == 0 || jz_debug_add(text, ", ")) && jz_debug_add(text, name.text)
      && jz_debug_add(text, ": ") && jz_debug_add_value(text, field);
  }
  return ok;
}

static bool
jz_debug_add_items(jz_debug_text* text, jz_value value)
{
  jz_value key;
  jz_value item;
  bool is_dict = jz_get_kind(value) == JZ_KIND_DICT;
  bool ok = jz_debug_add(text, "[");
  for (size_t i = 0; ok; ++i) {
    if (is_dict ? !jz_get_entry_at(value, i, &key, &item)
                : !jz_get_item(value, i, &item)) {
      ok = i > 0 || !is_dict || jz_debug_add(text, ":");
      break;
    }
    ok = i == 0 || jz_debug_add(text, ", ");
    if (is_dict) {
      ok = ok && jz_debug_add_value(text, key) && jz_debug_add(text, ": ");
    }
    ok = ok && jz_debug_add_value(text, item);
  }
  return ok && jz_debug_add(text, "]");
}

static bool
jz_debug_add_value(jz_debug_text* text, jz_value value)
{
  jz_name type = {0};
  jz_get_type(value, &type);
  switch (jz_get_kind(value)) {
    case JZ_KIND_STRING:
      return jz_debug_add_string(text, value);
    case JZ_KIND_ARRAY:
    case JZ_KIND_DICT:
      return jz_debug_add_items(text, value);
    case JZ_KIND_STRUCT:
      return jz_debug_add(text, type.text) && jz_debug_add(text, " { ")
          && jz_debug_add_fields(text, value) && jz_debug_add(text, " }");
    case JZ_KIND_ENUM: {
      jz_name member = {0};
      jz_name field;
      jz_value first;
      jz_get_member(value, &member);
      bool ok = jz_debug_add(text, type.text) && jz_debug_add(text, ".")
             && jz_debug_add(text, member.text);
      if (!ok || !jz_get_field_at(value, 0, &field, &first)) {
        return ok;
      }
      return jz_debug_add(text, "(") && jz_debug_add_fields(text, value)
          && jz_debug_add(text, ")");
    }
    case JZ_KIND_HANDLE:
      return jz_debug_add(text, type.text);
    case JZ_KIND_FUNCTION:
      return jz_debug_add(text, jz_value_function(value)->name);
    case JZ_KIND_NONE:
      return jz_debug_add(text, "(unset)");
    default: {
      jz_value string;
      if (!jz_value_to_string(value, &string)) {
        return false;
      }
      bool ok = jz_debug_add(text, jz_value_string(string)->data);
      jz_value_clear(&string);
      return ok;
    }
  }
}

static size_t
jz_debug_child_count(jz_value value)
{
  size_t count = 0;
  if (jz_get_count(value, &count)) {
    return count;
  }

  jz_name name;
  jz_value field;
  while (jz_get_field_at(value, count, &name, &field)) {
    ++count;
  }
  return count;
}

/* Takes over the value. Returns 0 when out of memory */
static size_t
jz_debug_add_ref(jz_debugger* debugger, jz_debug_ref ref)
{
  jz_debug_ref* refs = jz_grow(debugger->refs, &debugger->ref_capacity,
                               debugger->ref_count + 1, sizeof(*refs));
  if (!refs) {
    jz_value_clear(&ref.value);
    return 0;
  }

  debugger->refs = refs;
  refs[debugger->ref_count] = ref;
  return ++debugger->ref_count;
}

/* The type is NULL if only the value tells it */
static void
jz_debug_describe_value(jz_debugger* debugger,
                        yyjson_mut_doc* doc,
                        yyjson_mut_val* out,
                        const char* label,
                        const jz_type* type,
                        jz_value value)
{
  jz_debug_text text = {0};
  /* The running statement replaces the variable, and uses the old value up */
  bool is_gone = type && jz_is_null(value) && type->kind != JZ_TYPE_OPTIONAL
              && type->kind != JZ_TYPE_NULL;
  if (is_gone) {
    jz_debug_add(&text, "(moved)");
  } else {
    jz_debug_add_value(&text, value);
  }
  yyjson_mut_obj_add_strcpy(doc, out, label, text.data);
  if (type) {
    char name[256];
    yyjson_mut_obj_add_strcpy(doc, out, "type",
                              jz_type_format(type, name, sizeof(name)));
  }

  size_t count = jz_debug_child_count(value);
  size_t ref = 0;
  if (count > 0) {
    ref = jz_debug_add_ref(
      debugger,
      (jz_debug_ref){.kind = JZ_REF_VALUE, .value = jz_value_copy(value)});
  }
  yyjson_mut_obj_add_uint(doc, out, "variablesReference", ref);
  if (jz_get_kind(value) == JZ_KIND_ARRAY) {
    yyjson_mut_obj_add_uint(doc, out, "indexedVariables", count);
  }
}

static void
jz_debug_add_variable(jz_debugger* debugger,
                      jz_debug_answer* answer,
                      yyjson_mut_val* list,
                      const char* name,
                      const jz_type* type,
                      jz_value value)
{
  yyjson_mut_val* out = yyjson_mut_arr_add_obj(answer->doc, list);
  yyjson_mut_obj_add_strcpy(answer->doc, out, "name", name);
  jz_debug_describe_value(debugger, answer->doc, out, "value", type, value);
}

/* Variables */

/* Makes an object of what is spread over registers. The caller owns the value */
static bool
jz_debug_collect(const jz_type* type,
                 const jz_value* values,
                 bool is_flat,
                 size_t item_count,
                 jz_value* out)
{
  if (!is_flat) {
    *out = jz_value_copy(values[0]);
    return true;
  }
  if (type->kind == JZ_TYPE_STRUCT) {
    return jz_struct_box(type->struct_info, values, out);
  }
  if (!jz_array_new(item_count, out)) {
    return false;
  }

  jz_array_object* array = jz_value_array(*out);
  memcpy(array->items, values, item_count * sizeof(*values));
  array->count = item_count;
  return true;
}

static bool
jz_debug_collect_local(const jz_frame* frame,
                       const jz_debug_local* local,
                       jz_value* out)
{
  return jz_debug_collect(local->type, frame->base + local->reg,
                          local->is_flat, local->item_count, out);
}

/* The index is the one of the local plus one, or zero */
static const jz_debug_local*
jz_debug_local_at(const jz_function* function, uint32_t index)
{
  const jz_program* program = &function->script->program;
  return index > 0 ? &program->debug_functions[function - program->functions]
                        .locals[index - 1]
                   : NULL;
}

/* The one that was declared last, and `outer` leads to the others */
static const jz_debug_local*
jz_debug_last_local(const jz_frame* frame)
{
  const jz_function* function = frame->function;
  const jz_program* program = &function->script->program;
  if (!program->debug_functions || function->external) {
    return NULL;
  }

  const uint32_t* scopes =
    program->debug_functions[function - program->functions].scopes;
  return jz_debug_local_at(function,
                           scopes[frame->pc - function->code - 1]);
}

static const jz_debug_local*
jz_debug_outer_local(const jz_frame* frame, const jz_debug_local* local)
{
  return jz_debug_local_at(frame->function, local->outer);
}

/* NULL unless it is the script whose variables are there now */
static const jz_program*
jz_debug_global_program(const jz_debugger* debugger, size_t frame)
{
  const jz_script* script = debugger->frames[frame].function->script;
  for (size_t i = debugger->frame_count; i > 0; --i) {
    const jz_function* function = debugger->frames[i - 1].function;
    const jz_program* program = function ? &function->script->program : NULL;
    if (program && function == &program->functions[program->main]) {
      return function->script == script ? program : NULL;
    }
  }
  return NULL;
}

static bool
jz_debug_collect_global(const jz_debugger* debugger,
                        const jz_program* program,
                        size_t index,
                        jz_value* out)
{
  const jz_type* type = program->global_types[index];
  const jz_value* values = jz_vm_globals(debugger->vm) + index;
  return type && values[0].tag != JZ_TAG_UNSET
      && jz_debug_collect(type, values, jz_type_is_flat(type), 0, out);
}

static uint32_t
jz_debug_frame_line(const jz_frame* frame)
{
  const jz_function* function = frame->function;
  return function->external ? function->line
                            : function->lines[frame->pc - function->code - 1];
}

/* Returns NULL if the script goes on already */
static const jz_frame*
jz_debug_find_frame(const jz_debugger* debugger,
                    yyjson_val* args,
                    jz_debug_answer* answer,
                    size_t* index)
{
  yyjson_val* id = yyjson_obj_get(args, "frameId");
  *index = id ? (size_t)yyjson_get_uint(id) - 1 : debugger->frame_count - 1;
  if (*index >= debugger->frame_count || !debugger->frames[*index].function) {
    answer->error = "The script doesn't stand still there";
    return NULL;
  }
  return &debugger->frames[*index];
}

static void
jz_debug_on_stack_trace(jz_debugger* debugger,
                        yyjson_val* args,
                        jz_debug_answer* answer)
{
  yyjson_mut_doc* doc = answer->doc;
  yyjson_mut_val* list =
    yyjson_mut_obj_add_arr(doc, answer->body, "stackFrames");
  uint64_t start = yyjson_get_uint(yyjson_obj_get(args, "startFrame"));
  uint64_t levels = yyjson_get_uint(yyjson_obj_get(args, "levels"));
  uint64_t count = 0;
  for (size_t i = debugger->frame_count; i > 0; --i) {
    const jz_frame* frame = &debugger->frames[i - 1];
    const jz_function* function = frame->function;
    if (!function) {
      continue;
    }

    uint64_t position = count++;
    if (position < start || (levels > 0 && position - start >= levels)) {
      continue;
    }

    yyjson_mut_val* out = yyjson_mut_arr_add_obj(doc, list);
    yyjson_mut_obj_add_uint(doc, out, "id", i);
    yyjson_mut_obj_add_strcpy(doc, out, "name", function->name);
    yyjson_mut_obj_add_uint(
      doc, out, "line",
      jz_debug_line_out(debugger, jz_debug_frame_line(frame)));
    yyjson_mut_obj_add_uint(doc, out, "column", 1);
    const char* path = jz_debug_function_path(function->script, function);
    if (path) {
      char mapped[4096];
      jz_debug_map_path(path, debugger->remote_root, debugger->local_root,
                        mapped, sizeof(mapped));
      yyjson_mut_val* source = yyjson_mut_obj_add_obj(doc, out, "source");
      yyjson_mut_obj_add_strcpy(doc, source, "name", jz_path_basename(path));
      yyjson_mut_obj_add_strcpy(doc, source, "path", mapped);
    }
  }
  yyjson_mut_obj_add_uint(doc, answer->body, "totalFrames", count);
}

static void
jz_debug_add_scope(jz_debugger* debugger,
                   jz_debug_answer* answer,
                   yyjson_mut_val* list,
                   const char* name,
                   jz_debug_ref ref)
{
  yyjson_mut_val* out = yyjson_mut_arr_add_obj(answer->doc, list);
  yyjson_mut_obj_add_str(answer->doc, out, "name", name);
  yyjson_mut_obj_add_uint(answer->doc, out, "variablesReference",
                          jz_debug_add_ref(debugger, ref));
  yyjson_mut_obj_add_bool(answer->doc, out, "expensive", false);
}

static void
jz_debug_on_scopes(jz_debugger* debugger,
                   yyjson_val* args,
                   jz_debug_answer* answer)
{
  size_t index;
  if (!jz_debug_find_frame(debugger, args, answer, &index)) {
    return;
  }

  yyjson_mut_val* list =
    yyjson_mut_obj_add_arr(answer->doc, answer->body, "scopes");
  jz_debug_add_scope(debugger, answer, list, "Locals",
                     (jz_debug_ref){.kind = JZ_REF_LOCALS, .frame = index});
  if (jz_debug_global_program(debugger, index)) {
    jz_debug_add_scope(debugger, answer, list, "Globals",
                       (jz_debug_ref){.kind = JZ_REF_GLOBALS, .frame = index});
  }
}

/* The ones that were declared first come first */
static void
jz_debug_list_locals(jz_debugger* debugger,
                     jz_debug_answer* answer,
                     yyjson_mut_val* list,
                     const jz_frame* frame,
                     const jz_debug_local* last)
{
  size_t count = 0;
  const jz_debug_local* local = last;
  for (; local; local = jz_debug_outer_local(frame, local)) {
    ++count;
  }

  for (; count > 0; --count) {
    local = last;
    for (size_t i = 1; i < count; ++i) {
      local = jz_debug_outer_local(frame, local);
    }

    /* Another one with the same name can hide it */
    const jz_debug_local* other = last;
    while (other != local
           && !(local->name && other->name
                && strcmp(other->name, local->name) == 0)) {
      other = jz_debug_outer_local(frame, other);
    }
    jz_value value;
    if (local->name && other == local
        && jz_debug_collect_local(frame, local, &value)) {
      jz_debug_add_variable(debugger, answer, list, local->name, local->type,
                            value);
      jz_value_clear(&value);
    }
  }
}

static void
jz_debug_list_globals(jz_debugger* debugger,
                      jz_debug_answer* answer,
                      yyjson_mut_val* list,
                      const jz_program* program)
{
  for (size_t i = 0; program && i < program->global_count; ++i) {
    jz_value value;
    if (jz_debug_collect_global(debugger, program, i, &value)) {
      jz_debug_add_variable(debugger, answer, list, program->global_names[i],
                            program->global_types[i], value);
      jz_value_clear(&value);
    }
  }
}

static void
jz_debug_list_children(jz_debugger* debugger,
                       jz_debug_answer* answer,
                       yyjson_mut_val* list,
                       jz_value parent,
                       size_t start,
                       size_t count)
{
  size_t total = jz_debug_child_count(parent);
  start = start < total ? start : total;
  bool is_cut = count == 0 && total - start > JZ_DEBUG_CHILDREN_MAX;
  count = is_cut ? JZ_DEBUG_CHILDREN_MAX : count;
  count = count == 0 || count > total - start ? total - start : count;

  for (size_t i = start; i < start + count; ++i) {
    jz_debug_text text = {0};
    jz_name name;
    jz_value key;
    jz_value value = jz_null();
    if (jz_get_item(parent, i, &value)) {
      jz_utf8_format(text.data, sizeof(text.data), "%zu", i);
    } else if (jz_get_entry_at(parent, i, &key, &value)) {
      jz_debug_add_value(&text, key);
    } else if (jz_get_field_at(parent, i, &name, &value)) {
      jz_debug_add(&text, name.text);
    }
    jz_debug_add_variable(debugger, answer, list, text.data, NULL, value);
  }

  if (is_cut) {
    char more[64];
    snprintf(more, sizeof(more), "%zu more", total - start - count);
    yyjson_mut_val* out = yyjson_mut_arr_add_obj(answer->doc, list);
    yyjson_mut_obj_add_str(answer->doc, out, "name", "...");
    yyjson_mut_obj_add_strcpy(answer->doc, out, "value", more);
    yyjson_mut_obj_add_uint(answer->doc, out, "variablesReference", 0);
  }
}

static void
jz_debug_on_variables(jz_debugger* debugger,
                      yyjson_val* args,
                      jz_debug_answer* answer)
{
  size_t index =
    (size_t)yyjson_get_uint(yyjson_obj_get(args, "variablesReference")) - 1;
  if (index >= debugger->ref_count) {
    answer->error = "The script went on, so the value is gone";
    return;
  }

  yyjson_mut_val* list =
    yyjson_mut_obj_add_arr(answer->doc, answer->body, "variables");
  const jz_debug_ref ref = debugger->refs[index]; /* The list can move */
  switch (ref.kind) {
    case JZ_REF_LOCALS: {
      const jz_frame* frame = &debugger->frames[ref.frame];
      jz_debug_list_locals(debugger, answer, list, frame,
                           jz_debug_last_local(frame));
      break;
    }
    case JZ_REF_GLOBALS:
      jz_debug_list_globals(debugger, answer, list,
                            jz_debug_global_program(debugger, ref.frame));
      break;
    case JZ_REF_VALUE:
      jz_debug_list_children(
        debugger, answer, list, ref.value,
        (size_t)yyjson_get_uint(yyjson_obj_get(args, "start")),
        (size_t)yyjson_get_uint(yyjson_obj_get(args, "count")));
      break;
  }
}

/* Expressions, which are only a variable with fields and items */

static bool
jz_debug_same_name(const char* name, const char* text, size_t length)
{
  return name && strncmp(name, text, length) == 0 && !name[length];
}

/* The caller owns the value */
static bool
jz_debug_find_variable(const jz_debugger* debugger,
                       size_t index,
                       const char* name,
                       size_t length,
                       const jz_type** type,
                       jz_value* out)
{
  const jz_frame* frame = &debugger->frames[index];
  const jz_debug_local* local = jz_debug_last_local(frame);
  for (; local; local = jz_debug_outer_local(frame, local)) {
    if (jz_debug_same_name(local->name, name, length)) {
      *type = local->type;
      return jz_debug_collect_local(frame, local, out);
    }
  }

  const jz_program* program = jz_debug_global_program(debugger, index);
  for (size_t i = 0; program && i < program->global_count; ++i) {
    /* Inside of its package, a variable has a short name */
    const char* global = program->global_names[i];
    const char* dot = strrchr(global, '.');
    if (program->global_types[i]
        && jz_debug_same_name(dot ? dot + 1 : global, name, length)) {
      *type = program->global_types[i];
      return jz_debug_collect_global(debugger, program, i, out);
    }
  }
  return false;
}

static void
jz_debug_skip_spaces(const char** text)
{
  *text += strspn(*text, " \t\r\n");
}

static size_t
jz_debug_name_length(const char* text)
{
  return strspn(text, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                      "0123456789_");
}

static bool
jz_debug_evaluate(const jz_debugger* debugger,
                  size_t frame,
                  const char** text,
                  int depth,
                  const jz_type** type,
                  jz_value* out);

/* What is between the brackets */
static bool
jz_debug_evaluate_key(const jz_debugger* debugger,
                      size_t frame,
                      const char** text,
                      int depth,
                      jz_value* out)
{
  if (**text == '"') {
    const char* start = *text + 1;
    size_t length = strcspn(start, "\"\\");
    *text = start + length + 1;
    return start[length] == '"' && jz_new_string(start, length, out);
  }
  if (**text >= '0' && **text <= '9') {
    char* end;
    long number = strtol(*text, &end, 10);
    *text = end;
    *out = jz_int(number > INT32_MAX ? INT32_MAX : (int32_t)number);
    return true;
  }

  const jz_type* type;
  return depth < JZ_DEBUG_NESTED_MAX
      && jz_debug_evaluate(debugger,
                           frame,
                           text,
                           depth + 1,
                           &type,
                           out);
}

/* Goes as far as it can. The caller owns the value */
static bool
jz_debug_evaluate(const jz_debugger* debugger,
                  size_t frame,
                  const char** text,
                  int depth,
                  const jz_type** type,
                  jz_value* out)
{
  jz_debug_skip_spaces(text);
  size_t length = jz_debug_name_length(*text);
  jz_value value;
  if (length == 0
      || !jz_debug_find_variable(debugger, frame, *text, length, type,
                                 &value)) {
    return false;
  }
  *text += length;
  jz_debug_skip_spaces(text);

  while (**text == '.' || **text == '[') {
    bool is_field = **text == '.';
    bool ok = false;
    jz_value part;
    ++*text;
    jz_debug_skip_spaces(text);
    if (is_field) {
      length = jz_debug_name_length(*text);
      ok = jz_get_field(value, jz_id_of_text(*text, length), &part);
      *text += length;
    } else {
      jz_value key;
      ok = jz_debug_evaluate_key(debugger, frame, text, depth, &key);
      if (ok) {
        jz_debug_skip_spaces(text);
        int32_t index;
        ok = *(*text) == ']'
          && (jz_get_entry(value, key, &part)
              || (jz_get_int(key, &index) && index >= 0
                  && jz_get_item(value, (size_t)index, &part)));
        *text += ok;
        jz_value_clear(&key);
      }
    }

    part = ok ? jz_value_copy(part) : jz_null();
    jz_value_clear(&value);
    if (!ok) {
      return false;
    }
    value = part;
    *type = NULL;
    jz_debug_skip_spaces(text);
  }

  *out = value;
  return true;
}

static void
jz_debug_on_evaluate(jz_debugger* debugger,
                     yyjson_val* args,
                     jz_debug_answer* answer)
{
  size_t frame;
  const char* text = yyjson_get_str(yyjson_obj_get(args, "expression"));
  if (!text || !jz_debug_find_frame(debugger, args, answer, &frame)) {
    return;
  }

  const jz_type* type;
  jz_value value;
  bool ok = jz_debug_evaluate(debugger, frame, &text, 0, &type, &value);
  if (ok && !*text) {
    jz_debug_describe_value(debugger, answer->doc, answer->body, "result",
                            type, value);
  } else {
    answer->error = "This isn't a variable here, or one of its fields or "
                    "items, like `player.items[0]`";
  }
  if (ok) {
    jz_value_clear(&value);
  }
}

/* The rest of the protocol */

static void
jz_debug_on_initialize(jz_debugger* debugger,
                       yyjson_val* args,
                       jz_debug_answer* answer)
{
  yyjson_val* starts_at_1 = yyjson_obj_get(args, "linesStartAt1");
  debugger->first_line = yyjson_is_false(starts_at_1) ? 0 : 1;

  yyjson_mut_doc* doc = answer->doc;
  static const char* const abilities[] = {
    "supportsConfigurationDoneRequest",
    "supportsEvaluateForHovers",
    "supportsTerminateRequest",
    "supportTerminateDebuggee",
  };
  for (size_t i = 0; i < jz_countof(abilities); ++i) {
    yyjson_mut_obj_add_bool(doc, answer->body, abilities[i], true);
  }

  yyjson_mut_val* filter = yyjson_mut_arr_add_obj(
    doc,
    yyjson_mut_obj_add_arr(doc, answer->body, "exceptionBreakpointFilters"));
  yyjson_mut_obj_add_str(doc, filter, "filter", "errors");
  yyjson_mut_obj_add_str(doc, filter, "label", "Runtime errors");
  yyjson_mut_obj_add_bool(doc, filter, "default", true);
}

static void
jz_debug_set_root(char** root, const char* path)
{
  free(*root);
  *root = path ? jz_debug_copy(path) : NULL;
  /* Without the slash at the end, unless there is nothing else */
  size_t length = *root ? strlen(*root) : 0;
  if (length > 1 && ((*root)[length - 1] == '/' || (*root)[length - 1] == '\\')) {
    (*root)[length - 1] = 0;
  }
}

static void
jz_debug_on_attach(jz_debugger* debugger,
                   yyjson_val* args,
                   jz_debug_answer* answer)
{
  (void)answer;
  char directory[4096];
  const char* remote = yyjson_get_str(yyjson_obj_get(args, "remoteRoot"));
  if (jz_system_absolute(remote ? remote : ".", directory, sizeof(directory))) {
    remote = directory;
  }
  jz_debug_set_root(&debugger->remote_root, remote);
  jz_debug_set_root(&debugger->local_root,
                    yyjson_get_str(yyjson_obj_get(args, "localRoot")));
  if (yyjson_get_bool(yyjson_obj_get(args, "stopOnEntry"))) {
    debugger->step = JZ_STEP_ENTRY;
  }
}

static void
jz_debug_on_launch(jz_debugger* debugger,
                   yyjson_val* args,
                   jz_debug_answer* answer)
{
  (void)debugger;
  (void)args;
  answer->error = "The script runs already, so use `attach` instead of `launch`";
}

static void
jz_debug_on_set_exception_breakpoints(jz_debugger* debugger,
                                      yyjson_val* args,
                                      jz_debug_answer* answer)
{
  (void)answer;
  /* There is only one filter */
  debugger->stops_at_errors =
    yyjson_arr_size(yyjson_obj_get(args, "filters")) > 0;
}

static void
jz_debug_on_configuration_done(jz_debugger* debugger,
                               yyjson_val* args,
                               jz_debug_answer* answer)
{
  (void)args;
  (void)answer;
  debugger->is_ready = true;
}

static void
jz_debug_on_threads(jz_debugger* debugger,
                    yyjson_val* args,
                    jz_debug_answer* answer)
{
  (void)debugger;
  (void)args;
  yyjson_mut_val* thread = yyjson_mut_arr_add_obj(
    answer->doc, yyjson_mut_obj_add_arr(answer->doc, answer->body, "threads"));
  yyjson_mut_obj_add_int(answer->doc, thread, "id", JZ_DEBUG_THREAD);
  yyjson_mut_obj_add_str(answer->doc, thread, "name", "main");
}

static void
jz_debug_resume(jz_debugger* debugger, jz_debug_answer* answer, jz_step step)
{
  if (!debugger->is_paused) {
    answer->error = "The script is running";
    return;
  }

  debugger->is_paused = false;
  debugger->step = step;
  debugger->step_depth = debugger->frame_count;
}

static void
jz_debug_on_continue(jz_debugger* debugger,
                     yyjson_val* args,
                     jz_debug_answer* answer)
{
  (void)args;
  jz_debug_resume(debugger, answer, JZ_STEP_NONE);
  yyjson_mut_obj_add_bool(answer->doc, answer->body, "allThreadsContinued",
                          true);
}

static void
jz_debug_on_next(jz_debugger* debugger,
                 yyjson_val* args,
                 jz_debug_answer* answer)
{
  (void)args;
  jz_debug_resume(debugger, answer, JZ_STEP_OVER);
}

static void
jz_debug_on_step_in(jz_debugger* debugger,
                    yyjson_val* args,
                    jz_debug_answer* answer)
{
  (void)args;
  jz_debug_resume(debugger, answer, JZ_STEP_IN);
}

static void
jz_debug_on_step_out(jz_debugger* debugger,
                     yyjson_val* args,
                     jz_debug_answer* answer)
{
  (void)args;
  jz_debug_resume(debugger, answer, JZ_STEP_OUT);
}

static void
jz_debug_on_pause(jz_debugger* debugger,
                  yyjson_val* args,
                  jz_debug_answer* answer)
{
  (void)args;
  (void)answer;
  if (!debugger->is_paused) {
    debugger->step = JZ_STEP_PAUSE;
  }
}

static void
jz_debug_on_terminate(jz_debugger* debugger,
                      yyjson_val* args,
                      jz_debug_answer* answer)
{
  (void)args;
  (void)answer;
  debugger->is_ending = true;
  debugger->is_paused = false;
}

static void
jz_debug_on_disconnect(jz_debugger* debugger,
                       yyjson_val* args,
                       jz_debug_answer* answer)
{
  if (yyjson_get_bool(yyjson_obj_get(args, "terminateDebuggee"))) {
    jz_debug_on_terminate(debugger, args, answer);
  }
}

typedef void (*jz_debug_handler_fn)(jz_debugger* debugger,
                                    yyjson_val* args,
                                    jz_debug_answer* answer);

static void
jz_debug_handle(jz_debugger* debugger, yyjson_val* message)
{
  static const struct
  {
    const char* command;
    jz_debug_handler_fn fn;
  } handlers[] = {
    {"initialize", jz_debug_on_initialize},
    {"attach", jz_debug_on_attach},
    {"launch", jz_debug_on_launch},
    {"setBreakpoints", jz_debug_on_set_breakpoints},
    {"setExceptionBreakpoints", jz_debug_on_set_exception_breakpoints},
    {"configurationDone", jz_debug_on_configuration_done},
    {"threads", jz_debug_on_threads},
    {"stackTrace", jz_debug_on_stack_trace},
    {"scopes", jz_debug_on_scopes},
    {"variables", jz_debug_on_variables},
    {"evaluate", jz_debug_on_evaluate},
    {"continue", jz_debug_on_continue},
    {"next", jz_debug_on_next},
    {"stepIn", jz_debug_on_step_in},
    {"stepOut", jz_debug_on_step_out},
    {"pause", jz_debug_on_pause},
    {"terminate", jz_debug_on_terminate},
    {"disconnect", jz_debug_on_disconnect},
  };

  const char* command = yyjson_get_str(yyjson_obj_get(message, "command"));
  if (!command) {
    return; /* The editor only sends requests */
  }

  jz_debug_answer answer = jz_debug_answer_new();
  size_t i = 0;
  while (i < jz_countof(handlers)
         && strcmp(handlers[i].command, command) != 0) {
    ++i;
  }
  if (i < jz_countof(handlers)) {
    handlers[i].fn(debugger, yyjson_obj_get(message, "arguments"), &answer);
  } else {
    answer.error = "Jazz doesn't support this";
  }

  yyjson_mut_doc* doc = answer.doc;
  yyjson_mut_val* root = yyjson_mut_obj(doc);
  yyjson_mut_obj_add_str(doc, root, "type", "response");
  yyjson_mut_obj_add_uint(doc, root, "request_seq",
                          yyjson_get_uint(yyjson_obj_get(message, "seq")));
  yyjson_mut_obj_add_strcpy(doc, root, "command", command);
  yyjson_mut_obj_add_bool(doc, root, "success", !answer.error);
  if (answer.error) {
    yyjson_mut_obj_add_str(doc, root, "message", answer.error);
  } else {
    yyjson_mut_obj_add_val(doc, root, "body", answer.body);
  }
  jz_debug_send(debugger, doc, root);

  /* `attach` has the roots, which the breakpoints need */
  if (strcmp(command, "attach") == 0) {
    jz_debug_send_event(debugger, "initialized", jz_debug_answer_new());
  } else if (strcmp(command, "terminate") == 0) {
    jz_debug_send_event(debugger, "terminated", jz_debug_answer_new());
  } else if (strcmp(command, "disconnect") == 0
             && debugger->client != JZ_SOCKET_NONE) {
    jz_debug_drop_client(debugger);
  }
}

/* The message is NULL if nothing is wrong */
static void
jz_debug_pause(jz_debugger* debugger,
               const jz_frame* frames,
               size_t frame_count,
               const char* reason,
               const char* message)
{
  fflush(stdout);
  debugger->frames = frames;
  debugger->frame_count = frame_count;
  debugger->is_paused = true;
  debugger->step = JZ_STEP_NONE;

  jz_debug_answer event = jz_debug_answer_new();
  yyjson_mut_obj_add_str(event.doc, event.body, "reason", reason);
  yyjson_mut_obj_add_int(event.doc, event.body, "threadId", JZ_DEBUG_THREAD);
  yyjson_mut_obj_add_bool(event.doc, event.body, "allThreadsStopped", true);
  if (message) {
    yyjson_mut_obj_add_str(event.doc, event.body, "description",
                           "Runtime error");
    yyjson_mut_obj_add_strcpy(event.doc, event.body, "text", message);
  }
  jz_debug_send_event(debugger, "stopped", event);
  while (debugger->is_paused) {
    jz_debug_poll(debugger, -1);
  }

  jz_debug_release_refs(debugger);
  debugger->frames = NULL;
  debugger->frame_count = 0;
}

jz_debugger*
jz_debugger_new(jz_vm* vm, const char* address, uint16_t* port)
{
  jz_debugger* debugger = calloc(1, sizeof(*debugger));
  if (!debugger) {
    jz_report_out_of_memory(jz_vm_reporter(vm));
    return NULL;
  }

  char message[256] = "";
  debugger->vm = vm;
  debugger->client = JZ_SOCKET_NONE;
  debugger->countdown = JZ_DEBUG_INTERVAL;
  debugger->server = jz_socket_listen(address, port, message, sizeof(message));
  if (debugger->server == JZ_SOCKET_NONE) {
    jz_report_mistake(jz_vm_reporter(vm), NULL, 0, 0,
                      "No debugger can connect to `%s`: %s", address, message);
    free(debugger);
    return NULL;
  }
  return debugger;
}

void
jz_debugger_free(jz_debugger* debugger)
{
  if (!debugger) {
    return;
  }

  /* Gives the editor time to read everything and to disconnect */
  jz_debug_send_event(debugger, "terminated", jz_debug_answer_new());
  while (debugger->client != JZ_SOCKET_NONE && jz_debug_poll(debugger, 1000)) {
  }

  jz_debug_drop_client(debugger);
  jz_socket_close(debugger->server);
  free(debugger->input);
  free(debugger->refs);
  free(debugger);
}

bool
jz_debugger_wait(jz_debugger* debugger)
{
  while (!debugger->is_ready && !debugger->is_ending) {
    jz_debug_poll(debugger, -1);
  }

  bool goes_on = !debugger->is_ending;
  debugger->is_ending = false;
  return goes_on;
}

void
jz_debugger_hurry(jz_debugger* debugger)
{
  debugger->countdown = 1;
}

bool
jz_debugger_visit(jz_debugger* debugger,
                  const jz_frame* frames,
                  size_t frame_count,
                  bool has_breakpoint)
{
  if (--debugger->countdown == 0) {
    debugger->countdown = JZ_DEBUG_INTERVAL;
    jz_debug_poll(debugger, 0);
  }

  const char* reason = NULL;
  switch (debugger->step) {
    case JZ_STEP_NONE:
      break;
    case JZ_STEP_ENTRY:
      reason = debugger->is_ready ? "entry" : NULL;
      break;
    case JZ_STEP_PAUSE:
      reason = "pause";
      break;
    case JZ_STEP_IN:
      reason = "step";
      break;
    case JZ_STEP_OVER:
      reason = frame_count <= debugger->step_depth ? "step" : NULL;
      break;
    case JZ_STEP_OUT:
      reason = frame_count < debugger->step_depth ? "step" : NULL;
      break;
  }
  reason = has_breakpoint ? "breakpoint" : reason;
  if (reason && !debugger->is_ending && debugger->client != JZ_SOCKET_NONE) {
    jz_debug_pause(debugger, frames, frame_count, reason, NULL);
  }
  return !debugger->is_ending;
}

void
jz_debugger_fail(jz_debugger* debugger,
                 const jz_frame* frames,
                 size_t frame_count,
                 const char* message)
{
  if (!debugger->is_ending && debugger->is_ready
      && debugger->stops_at_errors) {
    jz_debug_pause(debugger, frames, frame_count, "exception", message);
  }
  debugger->is_ending = false; /* The call ends anyway */
}

void
jz_debugger_add_script(jz_debugger* debugger)
{
  if (!debugger->breakpoints) {
    return;
  }

  jz_debug_mark(debugger);
  const jz_breakpoint* breakpoint = debugger->breakpoints;
  while (breakpoint) {
    jz_debug_answer event = jz_debug_answer_new();
    yyjson_mut_obj_add_str(event.doc, event.body, "reason", "changed");
    jz_debug_describe_breakpoint(
      debugger, event.doc,
      yyjson_mut_obj_add_obj(event.doc, event.body, "breakpoint"), breakpoint);
    jz_debug_send_event(debugger, "breakpoint", event);
    /* They are gone if the editor is */
    breakpoint = debugger->breakpoints ? breakpoint->next : NULL;
  }
}

void
jz_debugger_print(jz_debugger* debugger,
                  bool is_error,
                  jz_value value,
                  const char* end)
{
  jz_value text;
  if (!debugger->is_ready || !jz_value_to_string(value, &text)) {
    return;
  }

  jz_debug_answer event = jz_debug_answer_new();
  const jz_string_object* string = jz_value_string(text);
  size_t length = strlen(end);
  char* line = malloc(string->length + length);
  if (line) {
    memcpy(line, string->data, string->length);
    memcpy(line + string->length, end, length);
    yyjson_mut_obj_add_str(event.doc, event.body, "category",
                           is_error ? "stderr" : "stdout");
    yyjson_mut_obj_add_strncpy(event.doc, event.body, "output", line,
                               string->length + length);
  }
  free(line);
  jz_value_clear(&text);
  jz_debug_send_event(debugger, "output", event);
}
