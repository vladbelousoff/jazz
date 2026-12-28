#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Call it once, before any other function. Returns false on failure */
bool
jz_init(void);

/*
 * Call it last, when all machines are freed and all values are released.
 * Debug builds report leaked memory here.
 */
void
jz_shutdown(void);

bool
jz_exec(const char* input);

bool
jz_dump_ast(const char* input);

/*
 * Takes 64 bits. A struct is an index into the instances of the thread, and
 * the nonce tells whether the instance is still the same one. Values that
 * need a pointer keep its upper bits in the nonce, and the rest in the index.
 */
typedef struct
{
  uint32_t tag   : 4;
  uint32_t nonce : 28;
  union
  {
    bool boolean;
    int32_t i32;
    float f32;
    uint32_t index;
  };
} jz_value;

/* Every thread needs its own machine, and can't share values with others */
typedef struct jz_vm jz_vm;

/*
 * Implements an `external` function. The arguments are borrowed, and for a
 * method the first one is `self`. Their types come from the declaration in
 * the script, so check what the jz_get functions return. The result starts
 * as null and must match the declared type. Return false to stop the program.
 */
typedef bool (*jz_external_fn)(jz_vm* vm,
                               const jz_value* args,
                               size_t arg_count,
                               jz_value* result,
                               void* user);

jz_vm*
jz_vm_new(void);

void
jz_vm_free(jz_vm* vm);

/*
 * Methods are named after their struct, for example "Texture.width". In a file
 * with `package game;`, all names start with it, like "game.Texture".
 */
bool
jz_vm_register(jz_vm* vm, const char* name, jz_external_fn fn, void* user);

bool
jz_vm_exec(jz_vm* vm, const char* input);

bool
jz_vm_dump_bytecode(jz_vm* vm, const char* input);

typedef struct jz_source jz_source;

/*
 * Gives the text of an imported file to the source, or returns false when there
 * is none. The path of `import game.math;` is "game/math.jz".
 */
typedef bool (*jz_loader_fn)(jz_source* source, const char* path, void* user);

/* Without a loader, or with NULL, imports come from the working directory */
void
jz_vm_set_loader(jz_vm* vm, jz_loader_fn loader, void* user);

/* Copies the text */
bool
jz_source_set(jz_source* source, const char* text, size_t length);

bool
jz_source_read(jz_source* source, const char* path);

void
jz_vm_error(jz_vm* vm, const char* fmt, ...);

/*
 * What a type parameter of the running `external` function stands for, spelled
 * like in a script. Returns NULL when there is none. Generic functions are
 * registered once for all types.
 */
const char*
jz_type_arg(const jz_vm* vm, size_t index);

jz_value
jz_null(void);

jz_value
jz_bool(bool value);

jz_value
jz_int(int32_t value);

jz_value
jz_float(float value);

/*
 * Values that do. Each function returns false when it runs out of memory, or
 * when the running program has no such struct or member of an enum.
 */
/* The text should be UTF-8, and the length is in bytes */
bool
jz_new_string(const char* text, size_t length, jz_value* out);

bool
jz_new_array(jz_value* out);

/* The host must set every field, defaults do not apply */
bool
jz_new_struct(jz_vm* vm, const char* name, jz_value* out);

/* The host must set every value that the member has */
bool
jz_new_enum(jz_vm* vm, const char* name, const char* member, jz_value* out);

bool
jz_new_handle(jz_vm* vm,
              const char* name,
              void* pointer,
              void (*release)(void* pointer),
              jz_value* out);

/* These take over the value, even when they fail */
bool
jz_array_push(jz_value* array, jz_value value);

/* For the fields of a struct, and the values of a member of an enum */
bool
jz_set_field(jz_value* target, const char* field, jz_value value);

bool
jz_is_null(jz_value value);

/* These return false when the value is something else. Results are borrowed */
bool
jz_get_bool(jz_value value, bool* out);

bool
jz_get_int(jz_value value, int32_t* out);

bool
jz_get_float(jz_value value, float* out);

bool
jz_get_string(jz_value value, const char** text, size_t* length);

bool
jz_get_handle(jz_value value, const char* name, void** out);

/* The name of the member, which is valid until the script ends */
bool
jz_get_enum(jz_value value, const char* name, const char** member);

/* The same fields as for jz_set_field */
bool
jz_get_field(jz_value value, const char* field, jz_value* out);

bool
jz_get_length(jz_value array, size_t* out);

bool
jz_get_item(jz_value array, size_t index, jz_value* out);

jz_value
jz_retain(jz_value value);

void
jz_release(jz_value value);

#ifdef __cplusplus
}
#endif
