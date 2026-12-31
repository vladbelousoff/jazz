#include "jz.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
  int32_t width;
  int releases;
} texture;

static bool
load_player(jz_vm* vm,
            const jz_value* args,
            size_t arg_count,
            jz_value* result,
            void* user)
{
  (void)user;
  const char* path;
  if (arg_count != 1 || !jz_get_string(args[0], &path, NULL)) {
    jz_vm_error(vm, "A path is needed");
    return false;
  }

  jz_value name;
  jz_value position;
  return jz_new_struct(vm, jz_id_of("Player"), result)
      && jz_new_struct(vm, jz_id_of("Vec2"), &position)
      && jz_set_field(&position, jz_id_of("x"), jz_float(1.0f))
      && jz_set_field(&position, jz_id_of("y"), jz_float(2.0f))
      && jz_set_field(result, jz_id_of("position"), position)
      && jz_new_string(path, strlen(path), &name)
      && jz_set_field(result, jz_id_of("name"), name)
      && jz_set_field(result, jz_id_of("hp"), jz_int(50));
}

static bool
load_nobody(jz_vm* vm,
            const jz_value* args,
            size_t arg_count,
            jz_value* result,
            void* user)
{
  (void)args;
  (void)arg_count;
  (void)user;
  return jz_new_struct(vm, jz_id_of("Player"), result);
}

static void
texture_release(void* pointer)
{
  ++((texture*)pointer)->releases;
}

static bool
texture_load(jz_vm* vm,
             const jz_value* args,
             size_t arg_count,
             jz_value* result,
             void* user)
{
  (void)args;
  (void)arg_count;
  return jz_new_handle(vm, jz_id_of("Texture"), user, texture_release, result);
}

/* Scripts can't write strings with quotes */
static bool
is_expected_json(jz_vm* vm,
                 const jz_value* args,
                 size_t arg_count,
                 jz_value* result,
                 void* user)
{
  (void)vm;
  (void)user;
  const char* text;
  if (arg_count != 1 || !jz_get_string(args[0], &text, NULL)) {
    return false;
  }

  *result = jz_bool(strcmp(text, "[\"<Texture>\",\"<Texture>\"]") == 0);
  return true;
}

static bool
texture_outdated(jz_vm* vm,
                 const jz_value* args,
                 size_t arg_count,
                 jz_value* result,
                 void* user)
{
  (void)args;
  (void)arg_count;
  jz_value old;
  jz_value field;
  void* pointer;
  if (!jz_new_handle(vm, jz_id_of("Texture"), user, NULL, &old)) {
    return false;
  }

  bool ok = jz_get_handle(old, jz_id_of("Texture"), &pointer) && pointer == user
         && !jz_get_field(old, jz_id_of("width"), &field);
  jz_release(old);
  *result = jz_bool(ok && !jz_get_handle(old, jz_id_of("Texture"), &pointer));
  return true;
}

static bool
texture_width(jz_vm* vm,
              const jz_value* args,
              size_t arg_count,
              jz_value* result,
              void* user)
{
  (void)vm;
  (void)user;
  void* pointer;
  if (arg_count != 1
      || !jz_get_handle(args[0], jz_id_of("Texture"), &pointer)) {
    return false;
  }

  *result = jz_int(((texture*)pointer)->width);
  return true;
}

static bool
twice(jz_vm* vm,
      const jz_value* args,
      size_t arg_count,
      jz_value* result,
      void* user)
{
  (void)vm;
  (void)user;
  size_t length;
  if (arg_count != 1 || !jz_get_length(args[0], &length)
      || !jz_new_array(result)) {
    return false;
  }

  for (size_t i = 0; i < length; ++i) {
    jz_value item;
    int32_t number;
    if (!jz_get_item(args[0], i, &item) || !jz_get_int(item, &number)
        || !jz_array_push(result, jz_int(number * 2))) {
      return false;
    }
  }

  return true;
}

static bool
describe(jz_vm* vm,
         const jz_value* args,
         size_t arg_count,
         jz_value* result,
         void* user)
{
  (void)vm;
  (void)user;
  const char* kind = "other";
  const char* text;
  int32_t number;
  size_t length;
  jz_value hp;
  if (arg_count != 1) {
    return false;
  }

  if (jz_is_null(args[0])) {
    kind = "null";
  } else if (jz_get_int(args[0], &number)) {
    kind = "int";
  } else if (jz_get_string(args[0], &text, NULL)) {
    kind = "string";
  } else if (jz_get_length(args[0], &length)) {
    kind = "array";
  } else if (jz_get_field(args[0], jz_id_of("hp"), &hp)) {
    kind = "player";
  }

  return jz_new_string(kind, strlen(kind), result);
}

/* Returns the first type, and fails unless there is only one */
static bool
type_name(jz_vm* vm,
          const jz_value* args,
          size_t arg_count,
          jz_value* result,
          void* user)
{
  (void)args;
  (void)arg_count;
  (void)user;
  const char* name = jz_type_arg_name(vm, 0);
  return name && jz_type_arg(vm, 0) == jz_id_of(name)
      && !jz_type_arg_name(vm, 1) && !jz_type_arg(vm, 1)
      && jz_new_string(name, strlen(name), result);
}

/* Returns what it gets as any type, which the machine has to check */
static bool
convert(jz_vm* vm,
        const jz_value* args,
        size_t arg_count,
        jz_value* result,
        void* user)
{
  (void)vm;
  (void)arg_count;
  (void)user;
  *result = jz_retain(args[0]);
  return true;
}

static bool
same(jz_vm* vm,
     const jz_value* args,
     size_t arg_count,
     jz_value* result,
     void* user)
{
  (void)vm;
  (void)arg_count;
  (void)user;
  *result = jz_retain(args[0]);
  return true;
}

/* Turns `Hit` into a `Hit` with twice the amount, and the rest into `Died` */
static bool
double_hit(jz_vm* vm,
           const jz_value* args,
           size_t arg_count,
           jz_value* result,
           void* user)
{
  (void)user;
  jz_id member;
  const char* name;
  if (arg_count != 1 || !jz_get_enum(args[0], jz_id_of("Event"), &member)
      || jz_get_enum(args[0], jz_id_of("Other"), &member)) {
    return false;
  }

  jz_value value;
  int32_t amount;
  if (!jz_get_member_name(args[0], &name) || jz_id_of(name) != member) {
    return false;
  }
  if (member != jz_id_of("Hit")) {
    return !jz_get_field(args[0], jz_id_of("amount"), &value)
        && jz_new_enum(vm, jz_id_of("Event"), jz_id_of("Died"), result)
        && !jz_set_field(result, jz_id_of("amount"), jz_int(1));
  }

  /* The argument has another reference, so this changes a copy */
  *result = jz_retain(args[0]);
  return jz_get_field(args[0], jz_id_of("amount"), &value)
      && jz_get_int(value, &amount)
      && jz_set_field(result, jz_id_of("amount"), jz_int(amount * 2))
      && !jz_set_field(result, jz_id_of("amount"), jz_bool(true))
      && !jz_set_field(result, jz_id_of("missing"), jz_int(1))
      && jz_get_field(args[0], jz_id_of("amount"), &value)
      && jz_get_int(value, &amount)
      && amount == 21;
}

/* Never sets the text */
static bool
incomplete_hit(jz_vm* vm,
               const jz_value* args,
               size_t arg_count,
               jz_value* result,
               void* user)
{
  (void)args;
  (void)arg_count;
  (void)user;
  jz_value value;
  return !jz_new_enum(vm, jz_id_of("Event"), jz_id_of("Missing"), &value)
      && !jz_new_enum(vm, jz_id_of("Missing"), jz_id_of("Hit"), &value)
      && jz_new_enum(vm, jz_id_of("Event"), jz_id_of("Hit"), result)
      && !jz_get_field(*result, jz_id_of("amount"), &value)
      && jz_set_field(result, jz_id_of("amount"), jz_int(1));
}

static bool
expect(jz_vm* vm,
       const jz_value* args,
       size_t arg_count,
       jz_value* result,
       void* user)
{
  (void)result;
  bool ok;
  if (arg_count != 1 || !jz_get_bool(args[0], &ok) || !ok) {
    jz_vm_error(vm, "The expectation failed");
    return false;
  }

  ++*(int*)user;
  return true;
}

/* An outdated struct is noticed, even when its slot is in use again */
static bool
outdated(jz_vm* vm,
         const jz_value* args,
         size_t arg_count,
         jz_value* result,
         void* user)
{
  (void)args;
  (void)arg_count;
  (void)user;
  jz_value old;
  jz_value hp;
  if (!jz_new_struct(vm, jz_id_of("Player"), &old)
      || !jz_set_field(&old, jz_id_of("hp"), jz_int(1))) {
    return false;
  }

  jz_release(old);
  if (!jz_new_struct(vm, jz_id_of("Player"), result)
      || !jz_set_field(result, jz_id_of("hp"), jz_int(2))) {
    return false;
  }

  jz_value items;
  bool ok = !jz_get_field(old, jz_id_of("hp"), &hp)
         && !jz_set_field(&old, jz_id_of("hp"), jz_int(3))
         && jz_new_array(&items);
  if (!ok) {
    return false;
  }

  void* pointer;
  ok = !jz_array_push(&items, old)
    && !jz_get_handle(*result, jz_id_of("Player"), &pointer);
  jz_release(items);
  jz_release(jz_retain(old));
  jz_release(old);
  return ok;
}

static bool
check(bool ok, const char* what)
{
  if (!ok) {
    fprintf(stderr, "Failed: %s\n", what);
  }

  return ok;
}

static char*
read_file(const char* path)
{
  FILE* file = fopen(path, "rb");
  char* text = calloc(1, 1 << 16);
  if (file && text) {
    fread(text, 1, (1 << 16) - 1, file);
  }
  if (file) {
    fclose(file);
  }

  return text;
}

static bool
check_utf8(jz_vm* vm)
{
  static const char* const valid[] = {
    "\xEF\xBB\xBF", /* A byte order mark alone */
    "\xEF\xBB\xBFlet x = 1;",
    "\"\x7F \xC2\x80 \xDF\xBF\";",
    "\"\xE0\xA0\x80 \xED\x9F\xBF \xEE\x80\x80 \xEF\xBF\xBF\";",
    "\"\xF0\x90\x80\x80 \xF4\x8F\xBF\xBF\";",
  };
  static const char* const invalid[] = {
    "\"\x80\";", /* A continuation without a start */
    "\"\xC3\";", /* Missing continuations */
    "\"\xE2\x82\";",
    "\"\xF0\x9F\x98\";",
    "// \xF0\x9F\x98", /* The same at the end of the text */
    "\"\xC1\xBF\";",   /* Longer than necessary */
    "\"\xE0\x9F\xBF\";",
    "\"\xF0\x8F\xBF\xBF\";",
    "\"\xED\xA0\x80\";",     /* A surrogate */
    "\"\xF4\x90\x80\x80\";", /* Above the last character */
    "\"\xFF\";",
  };

  bool ok = true;
  for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); ++i) {
    ok &= check(jz_vm_exec(vm, valid[i]), "valid UTF-8 is accepted");
  }
  for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
    ok &= check(!jz_vm_exec(vm, invalid[i]), "invalid UTF-8 is rejected");
  }

  return ok;
}

static int
host_main(int argc, char** argv)
{
  jz_vm* vm = jz_vm_new();
  char* example = argc > 1 ? read_file(argv[1]) : NULL;
  if (!vm || !example) {
    return 1;
  }

  texture image = {.width = 64};
  int expectations = 0;
  bool ok = jz_vm_register(vm, "loadPlayer", load_player, NULL)
         && jz_vm_register(vm, "loadTexture", texture_load, &image)
         && jz_vm_register(vm, "Texture.width", texture_width, NULL)
         && jz_vm_register(vm, "isExpectedJson", is_expected_json, NULL)
         && jz_vm_register(vm, "textureOutdated", texture_outdated, &image)
         && jz_vm_register(vm, "twice", twice, NULL)
         && jz_vm_register(vm, "expect", expect, &expectations);

  size_t length = strlen(example);
  snprintf(example + length, (1 << 16) - length, "%s",
           "external expect(ok: bool);\n"
           "expect(distance == 42.5);\n"
           "expect(nested == 14);\n"
           "expect(curried == 3);\n"
           "expect(combined == -14);\n"
           "expect(chained == -19.0);\n"
           "expect(fallback == 70);\n"
           "expect(facing);\n"
           "expect(scaled == -3904.0);\n"
           "expect(party[1] == moved);\n"
           "expect(party[2].name == \"bob.save\");\n"
           "expect(secondHp == 96);\n"
           "expect(canFight);\n"
           "expect(loadPlayer(\"bob\").name == \"bob\");\n");
  ok &= check(jz_vm_exec(vm, example), "expressions.jz");
  ok &= check(expectations == 13, "every expectation runs");

  ok &= check(jz_vm_exec(vm, "import json;\n"
                             "external struct Texture;\n"
                             "struct Texture impl {\n"
                             "  external width() -> int;\n"
                             "}\n"
                             "external loadTexture() -> Texture;\n"
                             "external twice(items: [int]) -> [int];\n"
                             "external expect(ok: bool);\n"
                             "let texture = loadTexture();\n"
                             "let same = [texture, texture];\n"
                             "expect(same[1].width() == 64);\n"
                             "expect(texture.toString() == \"<Texture>\");\n"
                             "external isExpectedJson(text: string) -> bool;\n"
                             "expect(isExpectedJson(json.encode(same)));\n"
                             "expect(texture == same[0]);\n"
                             "expect(texture == loadTexture());\n"
                             "external textureOutdated() -> bool;\n"
                             "expect(textureOutdated());\n"
                             "expect(twice([1, 2]) == [2, 4]);\n"),
              "handles and arrays");
  ok &= check(image.releases == 2, "each handle is released once");

  ok &= jz_vm_register(vm, "describe", describe, NULL)
     && jz_vm_register(vm, "describeAll", describe, NULL);
  ok &= check(jz_vm_exec(vm, "struct Player { hp: int = 100 }\n"
                             "external describe<T>(value: T) -> string;\n"
                             "external describeAll<T>(items: [T]) -> string;\n"
                             "external expect(ok: bool);\n"
                             "expect(describe(null) == \"null\");\n"
                             "expect(describe(1) == \"int\");\n"
                             "expect(describe(value: \"a\") == \"string\");\n"
                             "expect(describe([[1]]) == \"array\");\n"
                             "expect(describe(Player {}) == \"player\");\n"
                             "expect(describe(1.5) == \"other\");\n"
                             "expect(describeAll([1, 2]) == \"array\");\n"
                             "expect(describeAll([\"a\"]) == \"array\");\n"
                             "expect(describeAll([]) == \"array\");\n"
                             "let f = (n: int) => describe(n);\n"
                             "expect(f(1) == \"int\");\n"),
              "generic external functions");

  ok &= jz_vm_register(vm, "typeName", type_name, NULL)
     && jz_vm_register(vm, "Player.typeName", type_name, NULL)
     && jz_vm_register(vm, "convert", convert, NULL);
  ok &= check(!jz_type_arg(vm, 0) && !jz_type_arg_name(vm, 0),
              "no types outside of functions");
  ok &= check(jz_vm_exec(vm, "struct Player { hp: int = 100 }\n"
                             "struct Player impl {\n"
                             "  external typeName<T>(value: T) -> string;\n"
                             "}\n"
                             "external typeName<T>() -> string;\n"
                             "external convert<T, U>(value: T) -> U;\n"
                             "external expect(ok: bool);\n"
                             "expect(typeName<int>() == \"int\");\n"
                             "expect(typeName<[?Player]>()\n"
                             "  == \"[?Player]\");\n"
                             "expect(Player {}.typeName([1.5])\n"
                             "  == \"[float]\");\n"
                             "nested<T>(value: T) -> string {\n"
                             "  return typeName<[T]>();\n"
                             "}\n"
                             "expect(nested(true) == \"[bool]\");\n"
                             "expect(convert<int, ?int>(1) == 1);\n"
                             "expect(convert<?Player, Player>(Player {}).hp\n"
                             "  == 100);\n"),
              "type arguments");
  ok &= check(!jz_vm_exec(vm, "external convert<T, U>(value: T) -> U;\n"
                              "convert<int, string>(1);\n"),
              "wrong generic results are reported");
  ok &= check(!jz_vm_exec(vm, "external missing<T>(value: T);\n"
                              "missing(1);\n"),
              "generic functions have to be registered");

  ok &= jz_vm_register(vm, "same", same, NULL)
     && jz_vm_register(vm, "wrongType", same, NULL);
  ok &= check(jz_vm_exec(vm, "external same(f: (int) -> string) ->\n"
                             "  (int) -> string;\n"
                             "external expect(ok: bool);\n"
                             "label(text: string) -> (int) -> string {\n"
                             "  return same((n: int) => text + n.toString());\n"
                             "}\n"
                             "expect(label(\"a\")(1) == \"a1\");\n"
                             "expect(same(label(\"b\")) == label(\"b\"));\n"),
              "closures");
  ok &= check(!jz_vm_exec(vm, "external wrongType(f: () -> int) ->\n"
                              "  () -> string;\n"
                              "run(n: int) {\n"
                              "  wrongType(() => n);\n"
                              "}\n"
                              "run(1);\n"),
              "wrong closure types are reported");

  ok &= jz_vm_register(vm, "outdated", outdated, NULL);
  ok &= check(jz_vm_exec(vm, "struct Player { hp: int }\n"
                             "external outdated() -> Player;\n"
                             "external expect(ok: bool);\n"
                             "expect(outdated().hp == 2);\n"
                             "expect(outdated() == Player { hp: 2 });\n"),
              "outdated structs are noticed");

  ok &= jz_vm_register(vm, "doubleHit", double_hit, NULL)
     && jz_vm_register(vm, "incompleteHit", incomplete_hit, NULL);
  const char* enums = "enum Event { Hit(amount: int, by: string), Died }\n"
                      "external doubleHit(event: Event) -> Event;\n"
                      "external incompleteHit() -> Event;\n"
                      "external expect(ok: bool);\n"
                      "let hit = Event.Hit(21, \"a\" + \"b\");\n"
                      "expect(doubleHit(hit) == Event.Hit(42, \"ab\"));\n"
                      "expect(hit == Event.Hit(21, \"ab\"));\n"
                      "expect(doubleHit(Event.Died) == Event.Died);\n";
  ok &= check(jz_vm_exec(vm, enums), "enums");
  char incomplete[1024];
  snprintf(incomplete, sizeof(incomplete), "%sincompleteHit();\n", enums);
  ok &= check(!jz_vm_exec(vm, incomplete), "missing values are reported");

  const char* wrong = "struct Player { name: string }\n"
                      "external loadPlayer(path: string) -> Player;\n"
                      "loadPlayer(\"bob\");\n";
  ok &= check(!jz_vm_exec(vm, wrong), "missing structs are reported");
  ok &= jz_vm_register(vm, "loadPlayer", load_nobody, NULL);
  ok &= check(!jz_vm_exec(vm, wrong), "missing fields are reported");
  ok &= check(!jz_vm_exec(vm, "external expect(ok: int);\nexpect(1);\n"),
              "wrong argument types are reported");
  ok &= check(jz_vm_exec(vm, "let x = 1;"), "the machine still works");

  ok &= check_utf8(vm);

  free(example);
  jz_vm_free(vm);
  return !ok;
}

int
main(int argc, char** argv)
{
  if (!jz_init()) {
    return 1;
  }

  int status = host_main(argc, argv);
  jz_shutdown();
  return status;
}
