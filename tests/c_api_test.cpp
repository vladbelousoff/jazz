/* What jz.hpp hides: references, incomplete values and the loader */
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "jz.h"

#include <cstring>
#include <string>

static bool
run(jz_vm* vm, const char* text)
{
  jz_script* script = jz_script_load_text(vm, nullptr, text, std::strlen(text));
  bool ok = jz_script_run(script);
  jz_script_release(script);
  return ok;
}

struct machine
{
  jz_vm* vm = jz_vm_new();

  ~machine() { jz_vm_free(vm); }

  /* Runs a script that can use `expect` */
  bool
  exec(const std::string& script)
  {
    auto expect = [](jz_script*, const jz_value* args, size_t, jz_value*, void*) {
      bool ok;
      return jz_get_bool(args[0], &ok) && ok;
    };
    return jz_vm_register(vm, "expect", nullptr, expect, nullptr, nullptr)
        && run(vm, (script + "external expect(ok: bool);").c_str());
  }
};

TEST_CASE_FIXTURE(machine, "types can name the ones of a generic enum")
{
  auto nothing = [](jz_script* script, const jz_value*, size_t, jz_value* out, void*) {
    return jz_new_enum(script, jz_id_of("Option"), jz_id_of("None"), out);
  };
  const char* text = R"(
    enum Option<T> { None, Some(value: T) }
    external f(from: Option<[int]>) -> Option<string>;
    f(Option.None);
  )";
  for (const char* type : {"(Option<[int]>) -> Option<string>", "(Option) -> Option",
                           "( Option < [int] > ) -> Option<string>", "(Option<[?int]>) -> Option<string>"}) {
    CAPTURE(type);
    REQUIRE(jz_vm_register(vm, "f", type, nothing, nullptr, nullptr));
    CHECK(exec(text));
  }
  for (const char* type : {"(Option<int>) -> Option<string>", "(Option<[int]>) -> Option<?string>",
                           "(Option<[int], int>) -> Option", "([int<string>]) -> Option",
                           "(Option<[int]) -> Option", "(Option<>) -> Option"}) {
    CAPTURE(type);
    REQUIRE(jz_vm_register(vm, "f", type, nothing, nullptr, nullptr));
    CHECK_FALSE(exec(text));
  }
}

TEST_CASE_FIXTURE(machine, "a machine works after errors")
{
  CHECK_FALSE(run(vm, "let a: int = null;"));
  CHECK_FALSE(run(vm, "1 / 0;"));
  CHECK(run(vm, "let a = 1;"));
}

TEST_CASE_FIXTURE(machine, "handles are released once")
{
  int releases = 0;
  auto load = [](jz_script* script, const jz_value*, size_t, jz_value* out, void* user) {
    auto release = [](void* pointer) { ++*static_cast<int*>(pointer); };
    return jz_new_handle(script, jz_id_of("Texture"), user, release, out);
  };
  jz_vm_register(vm, "load", nullptr, load, &releases, nullptr);

  CHECK(exec(R"(
    external struct Texture;
    external load() -> Texture;
    let texture = load();
    let same = [texture, texture];
    expect(same[1] == texture);
    expect(texture == load());
    expect(texture.toString() == "<Texture>");
    expect([texture].toString() == ["<Texture>"].toString());
  )"));
  CHECK(releases == 2);
}

TEST_CASE_FIXTURE(machine, "a released struct is noticed when its memory is used again")
{
  auto spawn = [](jz_script* script, const jz_value*, size_t, jz_value* out, void*) {
    const jz_id player = jz_id_of("Player");
    const jz_id hp = jz_id_of("hp");
    jz_value old, items, field;
    REQUIRE(jz_new_struct(script, player, &old));
    CHECK(jz_set_field(&old, hp, jz_int(1)));
    jz_release(old);

    REQUIRE(jz_new_struct(script, player, out));
    CHECK(jz_set_field(out, hp, jz_int(2)));
    CHECK_FALSE(jz_get_field(old, hp, &field));
    CHECK_FALSE(jz_set_field(&old, hp, jz_int(3)));

    REQUIRE(jz_new_array(&items));
    CHECK_FALSE(jz_array_push(&items, old));
    jz_release(items);
    jz_release(jz_retain(old));
    return true;
  };
  jz_vm_register(vm, "spawn", nullptr, spawn, nullptr, nullptr);

  CHECK(exec(R"(
    struct Player { hp: int }
    external spawn() -> Player;
    expect(spawn() == Player { hp: 2 });
  )"));
}

TEST_CASE_FIXTURE(machine, "a released handle is noticed")
{
  auto load = [](jz_script* script, const jz_value*, size_t, jz_value*, void* user) {
    const jz_id texture = jz_id_of("Texture");
    jz_value handle, field;
    void* pointer;
    REQUIRE(jz_new_handle(script, texture, user, nullptr, &handle));
    CHECK(jz_get_handle(handle, texture, &pointer));
    CHECK(pointer == user);
    CHECK_FALSE(jz_get_handle(handle, jz_id_of("Sound"), &pointer));
    CHECK_FALSE(jz_get_field(handle, jz_id_of("width"), &field));

    jz_release(handle);
    CHECK_FALSE(jz_get_handle(handle, texture, &pointer));
    return true;
  };
  jz_vm_register(vm, "load", nullptr, load, vm, nullptr);

  CHECK(exec("external struct Texture; external load(); load();"));
}

TEST_CASE_FIXTURE(machine, "the owner of a shared handle is released")
{
  int releases = 0;
  auto load = [](jz_script* script, const jz_value*, size_t, jz_value* out, void* user) {
    const jz_id texture = jz_id_of("Texture");
    auto release = [](void* owner) { ++*static_cast<int*>(owner); };
    void* found;
    CHECK_FALSE(jz_new_shared_handle(script, texture, script, nullptr, release, out));
    REQUIRE(jz_new_handle(script, texture, script, nullptr, out));
    CHECK_FALSE(jz_get_handle_owner(*out, texture, &found));
    jz_release(*out);

    REQUIRE(jz_new_shared_handle(script, texture, script, user, release, out));
    CHECK(jz_get_handle(*out, texture, &found));
    CHECK(found == script);
    CHECK(jz_get_handle_owner(*out, texture, &found));
    CHECK(found == user);
    CHECK_FALSE(jz_get_handle_owner(*out, jz_id_of("Sound"), &found));
    return true;
  };
  jz_vm_register(vm, "load", nullptr, load, &releases, nullptr);

  CHECK(exec(R"(
    external struct Texture;
    external load() -> Texture;
    expect(load() == load());
  )"));
  CHECK(releases == 2);
}

TEST_CASE("dictionaries are made and read")
{
  auto string = [](const char* text) {
    jz_value out;
    REQUIRE(jz_new_string(text, std::strlen(text), &out));
    return out;
  };
  jz_value dict, key, value;
  size_t count;
  REQUIRE(jz_new_dict(&dict));
  CHECK_FALSE(jz_get_entry_at(dict, 0, &key, &value));
  CHECK(jz_dict_put(&dict, string("b"), jz_int(1)));
  CHECK(jz_dict_put(&dict, string("a"), string("old")));

  /* A shared one is copied, and a key keeps its place */
  jz_value old = jz_retain(dict);
  CHECK(jz_dict_put(&dict, string("b"), jz_int(2)));
  int32_t number;
  const char* text;
  CHECK(jz_get_count(dict, &count));
  CHECK(count == 2);
  REQUIRE(jz_get_entry_at(dict, 0, &key, &value));
  CHECK(jz_get_string(key, &text, nullptr));
  CHECK(std::string(text) == "b");
  CHECK(jz_get_int(value, &number));
  CHECK(number == 2);
  REQUIRE(jz_get_entry_at(old, 0, &key, &value));
  CHECK(jz_get_int(value, &number));
  CHECK(number == 1);
  CHECK_FALSE(jz_get_entry_at(dict, 2, &key, &value));
  jz_release(old);

  /* Keys of another type, which also must not leak the value */
  CHECK_FALSE(jz_dict_put(&dict, jz_int(1), string("value")));
  jz_release(dict);
  REQUIRE(jz_new_dict(&dict));
  CHECK_FALSE(jz_dict_put(&dict, jz_null(), string("value")));
  CHECK_FALSE(jz_dict_put(&dict, jz_float(1), string("value")));
  jz_release(dict);

  /* Arrays and dictionaries are not the same */
  jz_value array;
  REQUIRE(jz_new_array(&array));
  CHECK_FALSE(jz_dict_put(&array, string("a"), string("value")));
  CHECK_FALSE(jz_get_entry(array, jz_int(0), &value));
  CHECK_FALSE(jz_get_entry_at(array, 0, &key, &value));
  jz_release(array);
}

TEST_CASE_FIXTURE(machine, "values say what they are")
{
  const char text[] = "struct Point { x: int, y: int } struct Node { next: ?Node } "
                      "enum Event { Hit(amount: int), Died } external struct Image;";
  jz_script* script = jz_script_load_text(vm, nullptr, text, sizeof(text) - 1);
  REQUIRE(script);
  for (const char* name : {"Point", "Node", "Event", "Image"}) {
    CHECK(jz_script_has_type(script, jz_id_of(name)));
  }
  for (const char* name : {"Nope", "x", "Hit", "int", ""}) {
    CHECK_FALSE(jz_script_has_type(script, jz_id_of(name)));
  }

  jz_value point, part, event;
  jz_name name;
  size_t count;
  REQUIRE(jz_new_struct(script, jz_id_of("Point"), &point));
  CHECK_FALSE(jz_get_field_at(point, 0, &name, &part)); /* Not set yet */
  CHECK(jz_set_field(&point, jz_id_of("x"), jz_int(1)));
  CHECK(jz_set_field(&point, jz_id_of("y"), jz_int(2)));
  REQUIRE(jz_get_type(point, &name));
  CHECK(std::string(name.text) == "Point");
  CHECK(name.id == jz_id_of("Point"));
  REQUIRE(jz_get_field_at(point, 1, &name, &part));
  CHECK(std::string(name.text) == "y");
  CHECK(name.id == jz_id_of("y"));
  int32_t number;
  CHECK((jz_get_int(part, &number) && number == 2));
  CHECK_FALSE(jz_get_field_at(point, 2, &name, &part));
  CHECK_FALSE(jz_get_field_at(point, SIZE_MAX, &name, &part));
  CHECK_FALSE(jz_get_member(point, &name));
  CHECK_FALSE(jz_get_count(point, &count));
  jz_release(point);

  REQUIRE(jz_new_enum(script, jz_id_of("Event"), jz_id_of("Died"), &event));
  REQUIRE(jz_get_type(event, &name));
  CHECK(std::string(name.text) == "Event");
  REQUIRE(jz_get_member(event, &name));
  CHECK(name.id == jz_id_of("Died"));
  CHECK_FALSE(jz_get_field_at(event, 0, &name, &part));
  CHECK_FALSE(jz_get_type(jz_int(1), &name));
  CHECK_FALSE(jz_get_member(jz_null(), &name));

  int object = 0;
  jz_value image;
  REQUIRE(jz_new_handle(script, jz_id_of("Image"), &object, nullptr, &image));
  CHECK(jz_get_kind(image) == JZ_KIND_HANDLE);
  REQUIRE(jz_get_type(image, &name));
  CHECK(std::string(name.text) == "Image");
  CHECK_FALSE(jz_get_field_at(image, 0, &name, &part));
  jz_release(image);

  /* Keys of another type are not found */
  jz_value dict, key, found;
  REQUIRE(jz_new_dict(&dict));
  CHECK_FALSE(jz_get_entry(dict, jz_int(1), &found));
  REQUIRE(jz_new_string("one", 3, &key));
  CHECK(jz_dict_put(&dict, jz_retain(key), jz_int(1)));
  CHECK((jz_get_entry(dict, key, &found) && jz_get_int(found, &number)));
  CHECK(number == 1);
  CHECK_FALSE(jz_get_entry(dict, jz_int(1), &found));
  CHECK_FALSE(jz_get_entry(dict, event, &found));
  CHECK_FALSE(jz_get_entry(dict, jz_null(), &found));
  CHECK_FALSE(jz_get_entry(key, key, &found));
  jz_release(key);
  jz_release(dict);
  jz_script_release(script);
}

TEST_CASE_FIXTURE(machine, "changing a shared enum makes a copy")
{
  auto change = [](jz_script*, const jz_value* args, size_t, jz_value* out, void*) {
    const jz_id amount = jz_id_of("amount");
    *out = jz_retain(args[0]);
    CHECK(jz_set_field(out, amount, jz_int(42)));
    CHECK_FALSE(jz_set_field(out, amount, jz_bool(true)));
    CHECK_FALSE(jz_set_field(out, jz_id_of("missing"), jz_int(1)));
    return true;
  };
  jz_vm_register(vm, "change", nullptr, change, nullptr, nullptr);

  CHECK(exec(R"(
    enum Event { Hit(amount: int, by: string), Died }
    external change(event: Event) -> Event;
    let hit = Event.Hit(21, "Ada");
    expect(change(hit) == Event.Hit(42, "Ada"));
    expect(hit == Event.Hit(21, "Ada"));
  )"));
}

TEST_CASE_FIXTURE(machine, "the host has to set every field")
{
  const std::string script = R"(
    struct Player { name: string, hp: int = 100 }
    enum Event { Hit(amount: int), Died }
    external spawn() -> Player;
    external hit() -> Event;
  )";
  auto spawn = [](jz_script* script, const jz_value*, size_t, jz_value* out, void*) {
    jz_value name;
    return jz_new_struct(script, jz_id_of("Player"), out)
        && jz_new_string("Ada", 3, &name)
        && jz_set_field(out, jz_id_of("name"), name);
  };
  auto hit = [](jz_script* script, const jz_value*, size_t, jz_value* out, void*) {
    jz_value amount;
    CHECK_FALSE(jz_new_enum(script, jz_id_of("Event"), jz_id_of("Missing"), out));
    CHECK_FALSE(jz_new_enum(script, jz_id_of("Missing"), jz_id_of("Hit"), out));
    REQUIRE(jz_new_enum(script, jz_id_of("Event"), jz_id_of("Hit"), out));
    CHECK_FALSE(jz_get_field(*out, jz_id_of("amount"), &amount));
    return true;
  };
  jz_vm_register(vm, "spawn", nullptr, spawn, nullptr, nullptr);
  jz_vm_register(vm, "hit", nullptr, hit, nullptr, nullptr);

  CHECK_FALSE(exec(script + "spawn();"));
  CHECK_FALSE(exec(script + "hit();"));
}

TEST_CASE_FIXTURE(machine, "the result must have the declared type")
{
  auto same = [](jz_script*, const jz_value* args, size_t, jz_value* out, void*) {
    *out = jz_retain(args[0]);
    return true;
  };
  jz_vm_register(vm, "convert", nullptr, same, nullptr, nullptr);

  const std::string convert = R"(
    struct Player { hp: int = 100 }
    external convert<T, U>(value: T) -> U;
  )";
  CHECK(exec(convert + "expect(convert::<int, ?int>(1) == 1);"));
  CHECK(exec(convert + "expect(convert::<?Player, Player>(Player {}).hp == 100);"));
  CHECK_FALSE(exec(convert + "convert::<int, string>(1);"));
  CHECK(exec(convert + R"(
    let ages = ["Ada": 36];
    expect(convert::<[string: int], ?[string: int]>(ages) == ages);
  )"));
  CHECK(exec(R"(
    external convert(f: (int) -> int) -> (int) -> int;
    adder(bonus: int) -> (int) -> int {
      let add = convert((n: int) => n + bonus);
      return add;
    }
    expect(adder(5)(1) == 6);
  )"));
  CHECK_FALSE(exec(R"(
    external convert(f: () -> int) -> () -> string;
    convert(() => 1);
  )"));
}

TEST_CASE_FIXTURE(machine, "a loader provides the text of imports")
{
  int calls = 0;
  auto load = [](jz_source* source, const char* path, void* user) {
    ++*static_cast<int*>(user);
    const std::string name = path;
    if (name == "game/text.jz") {
      const char text[] = "package game; export one() -> int { return 1; } not a part of it";
      return jz_source_set(source, text, std::strlen(text) - 17);
    }
    if (name == "copy.jz") {
      return jz_source_read(source, "json.jz");
    }
    return name == "syntax.jz" ? jz_source_read(source, path)
                               : name == "empty.jz"; /* Without a text */
  };
  jz_vm_set_loader(vm, load, &calls, nullptr);

  CHECK(exec("import game.text; import game.text; expect(game.one() == 1);"));
  CHECK(calls == 1);
  CHECK_FALSE(exec("import json;"));
  CHECK_FALSE(exec("import empty;"));
  CHECK(exec(R"(
    import syntax;
    expect(match parseFile("game/text.jz") { Ok(_) => true, _ => false });
    expect(match parseFile("json.jz") { Ok(_) => false, _ => true });
  )"));

  /* Another file can't pretend to be the library */
  CHECK_FALSE(exec("import copy;"));

  jz_vm_set_loader(vm, nullptr, nullptr, nullptr);
  CHECK(exec(R"(import json; expect(json.encode([1]) == "[1]");)"));
}

TEST_CASE_FIXTURE(machine, "imports start next to the script")
{
  auto call = [&](jz_script* script, const char* name) {
    jz_value function, result;
    const char* text = "";
    REQUIRE(jz_script_find(script, name, "() -> string", &function));
    REQUIRE(jz_call(function, nullptr, 0, &result));
    jz_get_string(result, &text, nullptr);
    std::string copy = text;
    jz_release(result);
    return copy;
  };
  jz_script* script = jz_script_load(vm, "../tests/paths/scripts/hello.jz");
  REQUIRE(script);
  CHECK(call(script, "hello") == "next to the script, next to the script!");
  jz_script_release(script);

  /* The file of a text is only for reports */
  const char text[] = "import greeting;";
  CHECK_FALSE(jz_script_load_text(vm, "../tests/paths/scripts/hello.jz", text,
                                  sizeof(text) - 1));

  /* A loader gets the same paths for every script, and knows what they are for */
  std::string log;
  auto load = [](jz_source* source, const char* path, void* user) {
    *static_cast<std::string*>(user) +=
      std::string(jz_source_is_import(source) ? "import " : "file ") + path + "\n";
    return std::strcmp(path, "syntax.jz") == 0
           ? jz_source_read(source, path)
           : jz_source_set(source, "import syntax; parseFile(\"a.jz\");", 34);
  };
  jz_vm_set_loader(vm, load, &log, nullptr);
  script = jz_script_load(vm, "some/where.jz");
  CHECK(jz_script_run(script));
  CHECK(log == "file some/where.jz\nimport syntax.jz\nfile a.jz\n");
  jz_script_release(script);
  jz_vm_set_loader(vm, nullptr, nullptr, nullptr);
}

TEST_CASE_FIXTURE(machine, "functions with the same id aren't mixed up")
{
  const char* first = "nhl4frcjz6gl7f";
  const char* second = "n7534wrcpiesha";
  REQUIRE(jz_id_of(first) == jz_id_of(second));

  auto count = [](jz_script*, const jz_value*, size_t, jz_value*, void* user) {
    ++*static_cast<int*>(user);
    return true;
  };
  int calls[2] = {0, 0};
  REQUIRE(jz_vm_register(vm, first, nullptr, count, &calls[0], nullptr));
  CHECK_FALSE(exec("external n7534wrcpiesha(); n7534wrcpiesha();"));
  REQUIRE(jz_vm_register(vm, second, nullptr, count, &calls[1], nullptr));
  CHECK(exec("external nhl4frcjz6gl7f(); nhl4frcjz6gl7f();"));
  CHECK(calls[0] == 1);
  CHECK(calls[1] == 0);
  CHECK(exec("external n7534wrcpiesha(); n7534wrcpiesha();"));
  CHECK(calls[0] == 1);
  CHECK(calls[1] == 1);
}

TEST_CASE_FIXTURE(machine, "a script is loaded once and called many times")
{
  const char text[] = R"(
    struct World { names: [string] = [] }
    start() -> World { return World {}; }
    add(world: World, name: string) -> World {
      return World { ..world, names: [..world.names, name] };
    }
    fail(names: [string]) -> int { return names[5].length(); }
  not a part of it)";
  size_t length = std::strlen(text) - 16;
  jz_script* script = jz_script_load_text(vm, "world.jz", text, length);
  REQUIRE(script);

  jz_value start, add, fail, world;
  REQUIRE(jz_script_find(script, "start", nullptr, &start));
  REQUIRE(jz_script_find(script, "add", nullptr, &add));
  REQUIRE(jz_script_find(script, "fail", nullptr, &fail));
  CHECK_FALSE(jz_script_find(script, "missing", nullptr, &add));
  CHECK(jz_get_kind(start) == JZ_KIND_FUNCTION);
  REQUIRE(jz_call(start, nullptr, 0, &world));

  /* The array stays at its place, so nothing was copied */
  jz_value names;
  const char* first = nullptr;
  for (int i = 0; i < 100; ++i) {
    jz_value args[2] = {world, jz_null()};
    REQUIRE(jz_new_string("Ada", 3, &args[1]));
    REQUIRE(jz_call(add, args, 2, &world));
    REQUIRE(jz_get_field(world, jz_id_of("names"), &names));
    size_t count;
    CHECK((jz_get_count(names, &count) && count == size_t(i) + 1));
    jz_value item;
    const char* text_of_first;
    REQUIRE(jz_get_item(names, 0, &item));
    REQUIRE(jz_get_string(item, &text_of_first, nullptr));
    first = first ? first : text_of_first;
    CHECK(first == text_of_first);
  }

  /* Arguments are gone after a failure, and the result isn't needed */
  jz_value wrong[2] = {jz_retain(names), jz_retain(names)};
  CHECK_FALSE(jz_call(fail, wrong, 2, nullptr));
  jz_value other[2] = {jz_retain(world), jz_int(1)};
  CHECK_FALSE(jz_call(add, other, 2, nullptr));
  jz_value args[2] = {jz_retain(world), jz_null()};
  CHECK_FALSE(jz_call(jz_int(1), args, 2, nullptr));
  jz_value few = jz_null();
  REQUIRE(jz_new_array(&few));
  CHECK_FALSE(jz_call(fail, &few, 1, nullptr));
  jz_value all = jz_retain(names);
  CHECK(jz_call(fail, &all, 1, nullptr));

  jz_release(world);
  jz_script_release(script);
}

TEST_CASE("every kind of value is told apart")
{
  CHECK(jz_get_kind(jz_null()) == JZ_KIND_NULL);
  CHECK(jz_get_kind(jz_bool(false)) == JZ_KIND_BOOL);
  CHECK(jz_get_kind(jz_int(0)) == JZ_KIND_INT);
  CHECK(jz_get_kind(jz_float(0)) == JZ_KIND_FLOAT);

  jz_vm* vm = jz_vm_new();
  auto check = [](jz_script*, const jz_value* args, size_t, jz_value*, void*) {
    int32_t kind;
    return jz_get_int(args[1], &kind) && jz_get_kind(args[0]) == kind;
  };
  auto load = [](jz_script* script, const jz_value*, size_t, jz_value* out, void*) {
    jz_id name = jz_id_of("Texture");
    return jz_new_handle(script, name, script, nullptr, out);
  };
  jz_vm_register(vm, "check", nullptr, check, nullptr, nullptr);
  jz_vm_register(vm, "load", nullptr, load, nullptr, nullptr);
  CHECK(run(vm, R"(
    external struct Texture;
    external load() -> Texture;
    external check<T>(value: T, kind: int);
    struct Point { x: int = 0 }
    enum Event { Hit(amount: int), Died }
    check("a", 5);
    check([1], 6);
    check([1: 2], 7);
    check(Point {}, 8);
    check(Event.Died, 9);
    check(Event.Hit(1), 9);
    check(load(), 10);
    check(() => 1, 11);
  )"));
  jz_vm_free(vm);
}

TEST_CASE_FIXTURE(machine, "missing functions are found before the script runs")
{
  int calls = 0;
  auto count = [](jz_script*, const jz_value*, size_t, jz_value*, void* user) {
    ++*static_cast<int*>(user);
    return true;
  };
  jz_vm_register(vm, "count", nullptr, count, &calls, nullptr);
  CHECK_FALSE(run(vm, "external count(); external missing(); count();"));
  CHECK(calls == 0);
  CHECK(run(vm, "external count(); count();"));
  CHECK(calls == 1);
}

TEST_CASE_FIXTURE(machine, "the host spells types like a script")
{
  auto fn = [](jz_script*, const jz_value*, size_t, jz_value*, void*) { return true; };
  struct
  {
    const char* declared;
    const char* host;
    bool fits;
  } const types[] = {
    {"()", "()", true},
    {"()", " ( ) ", true},
    {"()", nullptr, true},
    {"()", "() -> _", true},
    {"()", "() -> int", false},
    {"() -> int", "()", false},
    {"() -> int", "()->int", true},
    {"() -> ?int", "() -> int", true},
    {"() -> int", "() -> ?int", false},
    {"() -> ?[int]", "() -> [int]", true},
    {"() -> [?int]", "() -> [int]", true},
    {"() -> [int]", "() -> [?int]", false},
    {"(a: int, b: string)", "(int,string)", true},
    {"(a: int, b: string)", "(int)", false},
    {"(a: int)", "(int, string)", false},
    {"(a: int)", "(?int)", true},
    {"(a: ?int)", "(int)", false},
    {"(a: [int])", "([?int])", true},
    {"(a: [int])", "([_])", true},
    {"(a: [int])", "([_: _])", false},
    {"(a: int)", "([_])", false},
    {"(a: [string: [int]])", "([string: [int]])", true},
    {"(a: [string: [int]])", "([string: [string]])", false},
    {"(a: [string: int])", "([int: int])", false},
    {"(a: [string: int])", "([string])", false},
    {"(a: Point)", "(Point)", true},
    {"(a: Point)", "(Poin)", false},
    {"(a: Point)", "(Points)", false},
    {"(a: ?Point)", "(?_)", true},
    {"(a: (?int) -> int)", "((int) -> ?int)", true},
    {"(a: (int) -> int)", "((?int) -> int)", false},
    {"(a: (int) -> ?int)", "((int) -> int)", false},
    {"() -> (int) -> int", "() -> (?int) -> int", true},
    {"() -> (?int) -> int", "() -> (int) -> int", false},
    {"(a: (int))", "((int))", true},
    {"(a: (int))", "((int) -> int)", false},
    {"(a: (int) -> int)", "((int))", false},
    {"(a: ?())", "(?())", true},
    {"() -> ()", "() -> ()", true},
    {"() -> ()", "()", false},
    {"(a: int)", "(int", false},
    {"(a: int)", "(int) int", false},
    {"(a: int)", "(int) -> ", false},
    {"(a: int)", "int", false},
    {"(a: int)", "_", true},
    {"(a: int)", "", false},
    {"(a: int)", "(_x)", false},
    {"(a: int)", "(,)", false},
    {"(a: [int])", "([int)", false},
    {"(a: [int])", "([])", false},
  };
  for (const auto& type : types) {
    CAPTURE(type.declared);
    CAPTURE(type.host);
    REQUIRE(jz_vm_register(vm, "f", type.host, fn, nullptr, nullptr));
    std::string text = "struct Point { x: int } external f";
    text = text + type.declared + ";";
    jz_script* script =
      jz_script_load_text(vm, nullptr, text.c_str(), text.size());
    CHECK((script != nullptr) == type.fits);
    jz_script_release(script);
  }

  const char text[] = "half(n: int) -> ?int { return n / 2; }";
  jz_script* script = jz_script_load_text(vm, nullptr, text, sizeof(text) - 1);
  REQUIRE(script);
  jz_value half;
  CHECK(jz_script_find(script, "half", "(int) -> ?int", &half));
  CHECK_FALSE(jz_script_find(script, "half", "(int) -> int", &half));
  CHECK_FALSE(jz_script_find(script, "half", "(?int) -> ?int", &half));
  jz_script_release(script);
}

TEST_CASE_FIXTURE(machine, "problems go to a reporter")
{
  struct counts
  {
    int reports;
    int releases;
  } state = {0, 0};
  auto report = [](const jz_report* problem, void* user) {
    ++static_cast<counts*>(user)->reports;
    CHECK(problem->file == nullptr);
    CHECK(problem->line == 1);
    CHECK(std::strcmp(problem->text, "Error at 1:5: Expected a name after `let`") == 0);
  };
  auto release = [](void* user) { ++static_cast<counts*>(user)->releases; };
  jz_vm_set_reporter(vm, report, &state, release);
  CHECK_FALSE(run(vm, "let = 1;"));
  CHECK(state.reports == 1);
  CHECK(state.releases == 0);

  jz_vm_set_reporter(vm, nullptr, nullptr, nullptr);
  CHECK(state.releases == 1);
  CHECK_FALSE(run(vm, "let = 1;"));
  CHECK(state.reports == 1);
}

TEST_CASE_FIXTURE(machine, "a method of the host implements a trait")
{
  auto load = [](jz_script* script, const jz_value*, size_t, jz_value* out, void*) {
    return jz_new_handle(script, jz_id_of("Texture"), script, nullptr, out);
  };
  auto name = [](jz_script*, const jz_value*, size_t, jz_value* out, void*) {
    return jz_new_string("texture", 7, out);
  };
  jz_vm_register(vm, "load", nullptr, load, nullptr, nullptr);
  jz_vm_register(vm, "Texture.name", nullptr, name, nullptr, nullptr);
  CHECK(exec(R"(
    trait Named { name() -> string; }
    external struct Texture;
    struct Texture impl Named { external name() -> string; }
    external load() -> Texture;
    nameOf<T: Named>(value: T) -> string { return value.name(); }
    expect(nameOf(load()) == "texture");
  )"));
}

TEST_CASE_FIXTURE(machine, "scripts must be valid UTF-8")
{
  const char* valid[] = {
    "\xEF\xBB\xBF", /* Only a byte order mark */
    "\xEF\xBB\xBFlet x = 1;",
    "// \x7F \xC2\x80 \xDF\xBF",
    "// \xE0\xA0\x80 \xED\x9F\xBF \xEE\x80\x80 \xEF\xBF\xBF",
    "// \xF0\x90\x80\x80 \xF4\x8F\xBF\xBF",
  };
  for (const char* script : valid) {
    CHECK_MESSAGE(run(vm, script), script);
  }

  const char* invalid[] = {
    "// \x80",  /* A continuation without a start */
    "// \xC3 ", /* Missing continuations */
    "// \xE2\x82 ",
    "// \xF0\x9F\x98 ",
    "// \xF0\x9F\x98",
    "// \xC1\xBF", /* Longer than necessary */
    "// \xE0\x9F\xBF",
    "// \xF0\x8F\xBF\xBF",
    "// \xED\xA0\x80",     /* A surrogate */
    "// \xF4\x90\x80\x80", /* Above the last character */
    "// \xFF",
  };
  for (const char* script : invalid) {
    CHECK_MESSAGE(!run(vm, script), script);
  }
}
