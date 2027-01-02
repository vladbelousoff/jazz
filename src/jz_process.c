#include "jz_process.h"

#include "jz_system.h"
#include "jz_utf8.h"
#include "jz_util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The host can load another process.jz, so nothing here trusts its declarations */

typedef struct
{
  jz_system_command command;
  const char** args;
  char** environment;
  const char* text; /* For the input */
  size_t length;
} jz_process;

static void
jz_process_free(jz_process* process)
{
  FILE* const files[] = {
    process->command.input,
    process->command.output,
    process->command.errors,
  };
  for (size_t i = 0; i < jz_countof(files); ++i) {
    if (files[i]) {
      fclose(files[i]);
    }
  }

  for (char** item = process->environment; item && *item; ++item) {
    free(*item);
  }
  free(process->environment);
  free(process->args);
}

/* Borrows the arguments. Returns false when something has the wrong type */
static bool
jz_process_get_args(jz_process* process, jz_value command)
{
  size_t count;
  if (!jz_get_count(command, &count) || count == 0) {
    return false;
  }

  process->args = calloc(count + 1, sizeof(*process->args));
  for (size_t i = 0; process->args && i < count; ++i) {
    jz_value arg;
    if (!jz_get_item(command, i, &arg)
        || !jz_get_string(arg, &process->args[i], NULL)) {
      return false;
    }
  }
  process->command.args = process->args;
  return process->args != NULL;
}

static bool
jz_process_get_environment(jz_process* process, jz_value variables)
{
  size_t count;
  if (!jz_get_count(variables, &count)) {
    return false;
  }

  process->environment = calloc(count + 1, sizeof(*process->environment));
  for (size_t i = 0; process->environment && i < count; ++i) {
    jz_value key;
    jz_value value;
    const char* name;
    const char* text;
    if (!jz_get_entry_at(variables, i, &key, &value)
        || !jz_get_string(key, &name, NULL)
        || !jz_get_string(value, &text, NULL)) {
      return false;
    }

    size_t size = strlen(name) + strlen(text) + 2;
    process->environment[i] = malloc(size);
    if (!process->environment[i]) {
      return false;
    }
    snprintf(process->environment[i], size, "%s=%s", name, text);
  }
  process->command.environment = (const char* const*)process->environment;
  return process->environment != NULL;
}

static bool
jz_process_get_options(jz_process* process, jz_value options)
{
  jz_value input;
  jz_value directory;
  jz_value environment;
  return jz_get_field(options, jz_id_of("input"), &input)
      && jz_get_field(options, jz_id_of("directory"), &directory)
      && jz_get_field(options, jz_id_of("environment"), &environment)
      && jz_get_string(input, &process->text, &process->length)
      && (jz_is_null(directory)
          || jz_get_string(directory, &process->command.directory, NULL))
      && jz_process_get_environment(process, environment);
}

/* Files can't get stuck, unlike pipes that nobody reads from */
static bool
jz_process_start(jz_process* process, int* code)
{
  jz_system_command* command = &process->command;
  command->output = jz_system_open_temporary();
  command->errors = jz_system_open_temporary();
  if (process->length > 0) {
    command->input = jz_system_open_temporary();
    if (!command->input
        || fwrite(process->text, 1, process->length, command->input)
             != process->length
        || fseek(command->input, 0, SEEK_SET) != 0) {
      return false;
    }
  }

  return command->output && command->errors && jz_system_run(command, code);
}

static bool
jz_process_add_text(jz_value* output, const char* field, FILE* file)
{
  long end = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
  char* text = end >= 0 ? malloc((size_t)end + 1) : NULL;
  bool ok = text && fseek(file, 0, SEEK_SET) == 0
         && fread(text, 1, (size_t)end, file) == (size_t)end;
  jz_value string;
  if (ok) {
    text[end] = 0;
    ok = jz_utf8_is_text(text, (size_t)end)
      && jz_new_string(text, (size_t)end, &string)
      && jz_set_field(output, jz_id_of(field), string);
  }

  free(text);
  return ok;
}

static bool
jz_process_finish(jz_script* script,
                  const char* member,
                  const char* field,
                  jz_value value,
                  jz_value* result)
{
  if (!jz_new_enum(script, jz_id_of("result.Result"), jz_id_of(member),
                   result)) {
    jz_release(value);
    return false;
  }
  return jz_set_field(result, jz_id_of(field), value);
}

static bool
jz_process_report(jz_script* script,
                  const jz_process* process,
                  const char* reason,
                  jz_value* result)
{
  char message[1024];
  size_t length = jz_utf8_format(message, sizeof(message), "Can't run %s: %s",
                                 process->args[0], reason);
  jz_value text;
  return jz_new_string(message, length, &text)
      && jz_process_finish(script, "Failed", "message", text, result);
}

bool
jz_process_run(jz_script* script,
               const jz_value* args,
               size_t arg_count,
               jz_value* result,
               void* user)
{
  (void)user;
  jz_process process = {0};
  if (arg_count != 2 || !jz_process_get_args(&process, args[0])
      || !jz_process_get_options(&process, args[1])) {
    jz_process_free(&process);
    jz_script_error(script, "`process.run` needs a program to run");
    return false;
  }

  int code = 0;
  bool ok;
  jz_value output = jz_null();
  if (!jz_process_start(&process, &code)) {
    ok = jz_process_report(script, &process, strerror(errno), result);
  } else if (!jz_new_struct(script, jz_id_of("process.Output"), &output)) {
    ok = false;
  } else if (!jz_process_add_text(&output, "output", process.command.output)
             || !jz_process_add_text(&output, "errors",
                                     process.command.errors)) {
    jz_release(output);
    ok = jz_process_report(script, &process, "It printed no UTF-8 text", result);
  } else {
    ok = jz_set_field(&output, jz_id_of("code"), jz_int(code))
      && jz_process_finish(script, "Ok", "value", output, result);
  }

  jz_process_free(&process);
  return ok;
}

/* Values in Jazz are text, so this skips the few variables that aren't */
static bool
jz_process_add_variable(const char* variable, void* user)
{
  jz_value* variables = user;
  const char* end = strchr(variable, '=');
  size_t length = strlen(variable);
  if (!end || !jz_utf8_is_text(variable, length)) {
    return true;
  }

  jz_value name;
  jz_value text;
  size_t name_length = (size_t)(end - variable);
  if (!jz_new_string(variable, name_length, &name)) {
    return false;
  }
  if (!jz_new_string(end + 1, length - name_length - 1, &text)) {
    jz_release(name);
    return false;
  }
  return jz_dict_put(variables, name, text);
}

bool
jz_process_environment(jz_script* script,
                       const jz_value* args,
                       size_t arg_count,
                       jz_value* result,
                       void* user)
{
  (void)script;
  (void)args;
  (void)user;
  jz_value variables;
  if (arg_count != 0 || !jz_new_dict(&variables)) {
    return false;
  }
  if (!jz_system_list_variables(jz_process_add_variable, &variables)) {
    jz_release(variables);
    return false;
  }
  *result = variables;
  return true;
}

bool
jz_process_fail(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)result;
  (void)user;
  const char* message;
  if (arg_count == 1 && jz_get_string(args[0], &message, NULL)) {
    jz_script_error(script, "%s", message);
  }
  return false;
}
