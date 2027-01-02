#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus) && __cplusplus >= 201402L \
  || defined(_MSVC_LANG) && _MSVC_LANG >= 201402L
#define JZ_CONSTEXPR constexpr
#else
#define JZ_CONSTEXPR
#endif

/* The library of a package only works with the version it was built for */
#define JZ_VERSION "0.1.0"

#if defined(_WIN32)
#define JZ_EXPORT __declspec(dllexport)
#else
#define JZ_EXPORT __attribute__((visibility("default")))
#endif

/* Only defined while Jazz itself becomes a shared library */
#if defined(JZ_SHARED) && JZ_SHARED
#define JZ_API JZ_EXPORT
#else
#define JZ_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Stands for the name of a type, a field, a member of an enum and so on, to
 * compare names like numbers. It is a hash of the name, so it is always the
 * same and never expires. Zero is no name. A script with two different names
 * that have the same id doesn't run.
 */
typedef uint64_t jz_id;

/* The text is valid as long as the script */
typedef struct
{
  const char* text;
  jz_id id;
} jz_name;

static inline JZ_CONSTEXPR jz_id
jz_id_of_text(const char* text, size_t length)
{
  /* FNV-1a */
  jz_id id = 0xcbf29ce484222325u;
  for (size_t i = 0; i < length; ++i) {
    id = (id ^ (unsigned char)text[i]) * 0x100000001b3u;
  }
  return id;
}

static inline JZ_CONSTEXPR jz_id
jz_id_of(const char* name)
{
  size_t length = 0;
  while (name[length]) {
    ++length;
  }
  return jz_id_of_text(name, length);
}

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

/* A file with its imports, and with types and functions of its own */
typedef struct jz_script jz_script;

/*
 * Implements an `external` function. The arguments are borrowed, and for a
 * method the first one is `self`. Their types come from the declaration in
 * the script, so check what the jz_get functions return. The result starts
 * as null and must match the declared type. Return false to stop the script.
 */
typedef bool (*jz_external_fn)(jz_script* script,
                               const jz_value* args,
                               size_t arg_count,
                               jz_value* result,
                               void* user);

JZ_API jz_vm*
jz_vm_new(void);

/* The scripts can't run anymore, but their values can still be read */
JZ_API void
jz_vm_free(jz_vm* vm);

/*
 * Methods are named after their struct, for example "Texture.width". In a
 * package, all names start with its own, like "game.Texture". A name can be
 * registered again, but scripts that are loaded keep the old function.
 *
 * The type is spelled like in a script, for example "(string, [int]) -> bool",
 * and starts with the struct for a method. `_` is any type. Scripts that
 * declare something else don't load, and NULL turns that check off.
 *
 * `release` can be NULL. It gets `user` when nothing needs the function
 * anymore, at the latest when the machine is freed, but not when this fails.
 */
JZ_API bool
jz_vm_register(jz_vm* vm,
               const char* name,
               const char* type,
               jz_external_fn fn,
               void* user,
               void (*release)(void* user));

/*
 * Lets a debugger connect, like the one of an editor that speaks the Debug
 * Adapter Protocol. The address is a port, or a host with a port like
 * "0.0.0.0:25299". Without a host, only this computer can connect, and port 0
 * picks a free one. Everyone who can connect can read and stop the scripts.
 *
 * Only works for scripts that are loaded after this, and makes them slower.
 * Returns the port, or 0 after reporting what is wrong.
 */
JZ_API uint16_t
jz_vm_debug(jz_vm* vm, const char* address);

/*
 * Waits until a debugger is connected and has set its breakpoints. Otherwise it
 * can connect while a script runs. Returns false when the debugger doesn't want
 * the script to run.
 */
JZ_API bool
jz_vm_wait_for_debugger(jz_vm* vm);

typedef struct jz_source jz_source;

/*
 * Gives the text of a file to the source, or returns false when there is none.
 * The path of `import game.math;` is "game/math.jz", in every file.
 */
typedef bool (*jz_loader_fn)(jz_source* source, const char* path, void* user);

/*
 * Without a loader, or with NULL, files come from the disk. Imports start next to
 * the file of jz_script_load, and everything else in the working directory.
 * `release` can be NULL. It gets `user` when the loader is replaced or the
 * machine is freed.
 */
JZ_API void
jz_vm_set_loader(jz_vm* vm,
                 jz_loader_fn loader,
                 void* user,
                 void (*release)(void* user));

/*
 * Lets scripts import the packages in this directory, when the loader doesn't
 * have such a file. The directory added first wins, and it doesn't have to
 * exist. Returns false when out of memory.
 */
JZ_API bool
jz_vm_add_packages(jz_vm* vm, const char* directory);

/*
 * Runs Meson for packages with source code but without a library for this
 * system. Until this is called, scripts can't use them. Needs the directory of
 * Jazz, which has its shared library, and this file in `include`.
 */
JZ_API bool
jz_vm_build_packages(jz_vm* vm, const char* directory);

typedef enum
{
  JZ_REPORT_LOAD, /* The script has a mistake, or needs what the host lacks */
  JZ_REPORT_RUN,  /* Something failed while the script was running */
} jz_report_kind;

/* A function that was waiting for the next one when something failed */
typedef struct
{
  const char* file;     /* NULL when it isn't known */
  uint32_t line;        /* Of the call */
  const char* function;
} jz_caller;

/* Valid until the reporter returns. New fields can follow at the end */
typedef struct
{
  jz_report_kind kind;
  const char* file;     /* NULL when it isn't known */
  uint32_t line;        /* From 1, or 0 when it isn't known */
  uint32_t column;      /* The same, and always 0 for JZ_REPORT_RUN */
  const char* function; /* The one that was running, or NULL */
  const char* message;
  const char* text; /* Everything above in one line */
  const jz_caller* callers; /* The innermost one comes first */
  size_t caller_count;
  size_t hidden_caller_count; /* More than these, far outside */
} jz_report;

typedef void (*jz_reporter_fn)(const jz_report* report, void* user);

/*
 * Without a reporter, or with NULL, problems go to stderr. It can't use the
 * machine. `release` works like for the loader.
 */
JZ_API void
jz_vm_set_reporter(jz_vm* vm,
                   jz_reporter_fn reporter,
                   void* user,
                   void (*release)(void* user));

/* Returns false to stop the script */
typedef bool (*jz_guard_fn)(void* user);

/*
 * Asks the guard after this many steps, again and again. A step is a round of a
 * loop or a call in the script, and each call from outside starts at zero. The
 * guard can't use the machine. With NULL, scripts can run forever. `release`
 * works like for the loader.
 */
JZ_API void
jz_vm_set_guard(jz_vm* vm,
                uint32_t steps,
                jz_guard_fn guard,
                void* user,
                void (*release)(void* user));

/* Copies the text */
JZ_API bool
jz_source_set(jz_source* source, const char* text, size_t length);

JZ_API bool
jz_source_read(jz_source* source, const char* path);

/* Otherwise the host or `syntax.parseFile` asked for this path */
JZ_API bool
jz_source_is_import(const jz_source* source);

/*
 * Gets the file from the loader, and checks and compiles it. Returns NULL
 * after reporting what is wrong, also when the host lacks a function. The
 * caller owns the script, and has to release its values before it.
 */
JZ_API jz_script*
jz_script_load(jz_vm* vm, const char* path);

/*
 * The same with a text. The file is only for reports, and can be NULL. Without a
 * loader, imports start in the working directory.
 */
JZ_API jz_script*
jz_script_load_text(jz_vm* vm,
                    const char* file,
                    const char* text,
                    size_t length);

JZ_API jz_script*
jz_script_retain(jz_script* script);

JZ_API void
jz_script_release(jz_script* script);

/* Runs what is outside of functions. Calls don't need it */
JZ_API bool
jz_script_run(jz_script* script);

/*
 * Finds a function by its full name, like "game.update" or "Player.heal".
 * Generic and external functions can't be found. The type is the same as for
 * jz_vm_register, and another one is reported. The caller owns the result.
 */
JZ_API bool
jz_script_find(const jz_script* script,
               const char* name,
               const char* type,
               jz_value* out);

/*
 * Calls a function of a script, also while one runs, but not while an object
 * is released. Takes over the arguments, even when it fails, so that values
 * which nobody else has can change without a copy. The caller owns the result,
 * and `out` can be NULL.
 */
JZ_API bool
jz_call(jz_value function, jz_value* args, size_t arg_count, jz_value* out);

/*
 * Explains why the running `external` function returns false. Outside of one,
 * it reports the message right away.
 */
JZ_API void
jz_script_error(jz_script* script, const char* fmt, ...);

/*
 * What a type parameter of the running `external` function stands for, spelled
 * like in a script, for example "[int]". Returns false when there is none.
 * Generic functions are registered once for all types.
 */
JZ_API bool
jz_script_type_arg(const jz_script* script, size_t index, jz_name* out);

/* Whether the script has a struct, an enum or an external struct like this */
JZ_API bool
jz_script_has_type(const jz_script* script, jz_id name);

/* These need no memory, so they can't fail and don't have to be released */
JZ_API jz_value
jz_null(void);

JZ_API jz_value
jz_bool(bool value);

JZ_API jz_value
jz_int(int32_t value);

JZ_API jz_value
jz_float(float value);

/*
 * These need memory, and the caller owns the new value. Each function returns
 * false when it runs out of memory, or when the script has no such struct, enum
 * or member.
 */

/* The text should be UTF-8, and the length is in bytes */
JZ_API bool
jz_new_string(const char* text, size_t length, jz_value* out);

JZ_API bool
jz_new_array(jz_value* out);

JZ_API bool
jz_new_dict(jz_value* out);

/* The host must set every field, defaults do not apply */
JZ_API bool
jz_new_struct(jz_script* script, jz_id name, jz_value* out);

/* The host must set every value that the member has */
JZ_API bool
jz_new_enum(jz_script* script, jz_id name, jz_id member, jz_value* out);

JZ_API bool
jz_new_handle(jz_script* script,
              jz_id name,
              void* pointer,
              void (*release)(void* pointer),
              jz_value* out);

/*
 * For an object with several owners. The owner is what keeps the object alive
 * for the script, like a counted reference, and is released instead of the
 * pointer. It can't be NULL.
 */
JZ_API bool
jz_new_shared_handle(jz_script* script,
                     jz_id name,
                     void* pointer,
                     void* owner,
                     void (*release)(void* owner),
                     jz_value* out);

/* These take over the value, even when they fail */
JZ_API bool
jz_array_push(jz_value* array, jz_value value);

/*
 * Replaces the value when the key exists. Takes over the key too, which must be
 * an int, a bool, a string or a member of an enum, like all others in there.
 */
JZ_API bool
jz_dict_put(jz_value* dict, jz_value key, jz_value value);

/* For the fields of a struct, and the values of a member of an enum */
JZ_API bool
jz_set_field(jz_value* target, jz_id field, jz_value value);

typedef enum
{
  JZ_KIND_NONE, /* A struct that was released already */
  JZ_KIND_NULL,
  JZ_KIND_BOOL,
  JZ_KIND_INT,
  JZ_KIND_FLOAT,
  JZ_KIND_STRING,
  JZ_KIND_ARRAY,
  JZ_KIND_DICT,
  JZ_KIND_STRUCT,
  JZ_KIND_ENUM,
  JZ_KIND_HANDLE,
  JZ_KIND_FUNCTION,
} jz_kind;

JZ_API jz_kind
jz_get_kind(jz_value value);

JZ_API bool
jz_is_null(jz_value value);

/*
 * These return false when the value is something else, or has no such part.
 * Results are borrowed, and names are valid as long as the script.
 */

/* Of a struct, an enum or a handle */
JZ_API bool
jz_get_type(jz_value value, jz_name* out);

JZ_API bool
jz_get_bool(jz_value value, bool* out);

JZ_API bool
jz_get_int(jz_value value, int32_t* out);

JZ_API bool
jz_get_float(jz_value value, float* out);

JZ_API bool
jz_get_string(jz_value value, const char** text, size_t* length);

JZ_API bool
jz_get_handle(jz_value value, jz_id name, void** out);

/* Only for a handle that was made with jz_new_shared_handle */
JZ_API bool
jz_get_handle_owner(jz_value value, jz_id name, void** out);

JZ_API bool
jz_get_enum(jz_value value, jz_id name, jz_id* member);

/* For a value of any enum */
JZ_API bool
jz_get_member(jz_value value, jz_name* out);

/* The same fields as for jz_set_field */
JZ_API bool
jz_get_field(jz_value value, jz_id field, jz_value* out);

/* In the order of the script. The index after the last one returns false */
JZ_API bool
jz_get_field_at(jz_value value, size_t index, jz_name* name, jz_value* out);

/* Of an array or a dictionary */
JZ_API bool
jz_get_count(jz_value value, size_t* out);

JZ_API bool
jz_get_item(jz_value array, size_t index, jz_value* out);

/* Only borrows the key */
JZ_API bool
jz_get_entry(jz_value dict, jz_value key, jz_value* out);

/* The entries are in the order in which their keys were added */
JZ_API bool
jz_get_entry_at(jz_value dict, size_t index, jz_value* key, jz_value* out);

JZ_API jz_value
jz_retain(jz_value value);

JZ_API void
jz_release(jz_value value);

/* For the libraries of packages */

JZ_EXPORT const char*
jz_package_version(void);

JZ_EXPORT bool
jz_package_init(jz_vm* vm);

/*
 * Starts the function that every library of a package needs, like
 * JZ_PACKAGE(vm) { ... }. It runs for every script that needs the library, and
 * registers functions with names like "hello.add". They are released together
 * with the script. Return false when it can't start.
 */
#define JZ_PACKAGE(vm)     \
  const char*              \
  jz_package_version(void) \
  {                        \
    return JZ_VERSION;     \
  }                        \
                           \
  bool                     \
  jz_package_init(jz_vm* vm)

/* Explains why JZ_PACKAGE returns false */
JZ_API void
jz_package_error(jz_vm* vm, const char* fmt, ...);

#ifdef __cplusplus
}
#endif
