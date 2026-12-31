/* What jz.hpp hides: references, incomplete values and the loader */
#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include "jz.h"

#include <cstring>
#include <string>

struct machine
{
  jz_vm* vm = jz_vm_new();

  ~machine() { jz_vm_free(vm); }

  /* Runs a script that can use `expect` */
  bool
  exec(const std::string& script)
  {
    auto expect = [](jz_vm*, const jz_value* args, size_t, jz_value*, void*) {
      bool ok;
      return jz_get_bool(args[0], &ok) && ok;
    };
    return jz_vm_register(vm, "expect", expect, nullptr)
        && jz_vm_exec(vm, ("external expect(ok: bool);" + script).c_str());
  }
};

TEST_CASE("scripts run without a machine")
{
  CHECK(jz_exec("let a = 1;"));
  CHECK_FALSE(jz_exec("let a = ;"));
  CHECK(jz_dump_ast("let a = 1;"));
}

TEST_CASE_FIXTURE(machine, "a machine works after errors")
{
  CHECK_FALSE(jz_vm_exec(vm, "let a: int = null;"));
  CHECK_FALSE(jz_vm_exec(vm, "1 / 0;"));
  CHECK(jz_vm_exec(vm, "let a = 1;"));
  CHECK(jz_vm_dump_bytecode(vm, "let a = 1;"));
}

TEST_CASE_FIXTURE(machine, "handles are released once")
{
  int releases = 0;
  auto load = [](jz_vm* vm, const jz_value*, size_t, jz_value* out, void* user) {
    auto release = [](void* pointer) { ++*static_cast<int*>(pointer); };
    return jz_new_handle(vm, jz_id_of("Texture"), user, release, out);
  };
  jz_vm_register(vm, "load", load, &releases);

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
  auto spawn = [](jz_vm* vm, const jz_value*, size_t, jz_value* out, void*) {
    const jz_id player = jz_id_of("Player");
    const jz_id hp = jz_id_of("hp");
    jz_value old, items, field;
    REQUIRE(jz_new_struct(vm, player, &old));
    CHECK(jz_set_field(&old, hp, jz_int(1)));
    jz_release(old);

    REQUIRE(jz_new_struct(vm, player, out));
    CHECK(jz_set_field(out, hp, jz_int(2)));
    CHECK_FALSE(jz_get_field(old, hp, &field));
    CHECK_FALSE(jz_set_field(&old, hp, jz_int(3)));

    REQUIRE(jz_new_array(&items));
    CHECK_FALSE(jz_array_push(&items, old));
    jz_release(items);
    jz_release(jz_retain(old));
    return true;
  };
  jz_vm_register(vm, "spawn", spawn, nullptr);

  CHECK(exec(R"(
    struct Player { hp: int }
    external spawn() -> Player;
    expect(spawn() == Player { hp: 2 });
  )"));
}

TEST_CASE_FIXTURE(machine, "a released handle is noticed")
{
  auto load = [](jz_vm* vm, const jz_value*, size_t, jz_value*, void* user) {
    const jz_id texture = jz_id_of("Texture");
    jz_value handle, field;
    void* pointer;
    REQUIRE(jz_new_handle(vm, texture, user, nullptr, &handle));
    CHECK(jz_get_handle(handle, texture, &pointer));
    CHECK(pointer == user);
    CHECK_FALSE(jz_get_handle(handle, jz_id_of("Sound"), &pointer));
    CHECK_FALSE(jz_get_field(handle, jz_id_of("width"), &field));

    jz_release(handle);
    CHECK_FALSE(jz_get_handle(handle, texture, &pointer));
    return true;
  };
  jz_vm_register(vm, "load", load, vm);

  CHECK(exec("external struct Texture; external load(); load();"));
}

TEST_CASE_FIXTURE(machine, "the owner of a shared handle is released")
{
  int releases = 0;
  auto load = [](jz_vm* vm, const jz_value*, size_t, jz_value* out, void* user) {
    const jz_id texture = jz_id_of("Texture");
    auto release = [](void* owner) { ++*static_cast<int*>(owner); };
    void* found;
    CHECK_FALSE(jz_new_shared_handle(vm, texture, vm, nullptr, release, out));
    REQUIRE(jz_new_handle(vm, texture, vm, nullptr, out));
    CHECK_FALSE(jz_get_handle_owner(*out, texture, &found));
    jz_release(*out);

    REQUIRE(jz_new_shared_handle(vm, texture, vm, user, release, out));
    CHECK(jz_get_handle(*out, texture, &found));
    CHECK(found == vm);
    CHECK(jz_get_handle_owner(*out, texture, &found));
    CHECK(found == user);
    CHECK_FALSE(jz_get_handle_owner(*out, jz_id_of("Sound"), &found));
    return true;
  };
  jz_vm_register(vm, "load", load, &releases);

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
  CHECK_FALSE(jz_get_entry(dict, 0, &key, &value));
  CHECK(jz_dict_put(&dict, string("b"), jz_int(1)));
  CHECK(jz_dict_put(&dict, string("a"), string("old")));

  /* A shared one is copied, and a key keeps its place */
  jz_value old = jz_retain(dict);
  CHECK(jz_dict_put(&dict, string("b"), jz_int(2)));
  int32_t number;
  const char* text;
  CHECK(jz_get_entry_count(dict, &count));
  CHECK(count == 2);
  REQUIRE(jz_get_entry(dict, 0, &key, &value));
  CHECK(jz_get_string(key, &text, nullptr));
  CHECK(std::string(text) == "b");
  CHECK(jz_get_int(value, &number));
  CHECK(number == 2);
  REQUIRE(jz_get_entry(old, 0, &key, &value));
  CHECK(jz_get_int(value, &number));
  CHECK(number == 1);
  CHECK_FALSE(jz_get_entry(dict, 2, &key, &value));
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
  CHECK_FALSE(jz_get_entry_count(array, &count));
  CHECK_FALSE(jz_get_entry(array, 0, &key, &value));
  jz_release(array);
}

TEST_CASE_FIXTURE(machine, "changing a shared enum makes a copy")
{
  auto change = [](jz_vm*, const jz_value* args, size_t, jz_value* out, void*) {
    const jz_id amount = jz_id_of("amount");
    *out = jz_retain(args[0]);
    CHECK(jz_set_field(out, amount, jz_int(42)));
    CHECK_FALSE(jz_set_field(out, amount, jz_bool(true)));
    CHECK_FALSE(jz_set_field(out, jz_id_of("missing"), jz_int(1)));
    return true;
  };
  jz_vm_register(vm, "change", change, nullptr);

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
  auto spawn = [](jz_vm* vm, const jz_value*, size_t, jz_value* out, void*) {
    jz_value name;
    return jz_new_struct(vm, jz_id_of("Player"), out)
        && jz_new_string("Ada", 3, &name)
        && jz_set_field(out, jz_id_of("name"), name);
  };
  auto hit = [](jz_vm* vm, const jz_value*, size_t, jz_value* out, void*) {
    jz_value amount;
    CHECK_FALSE(jz_new_enum(vm, jz_id_of("Event"), jz_id_of("Missing"), out));
    CHECK_FALSE(jz_new_enum(vm, jz_id_of("Missing"), jz_id_of("Hit"), out));
    REQUIRE(jz_new_enum(vm, jz_id_of("Event"), jz_id_of("Hit"), out));
    CHECK_FALSE(jz_get_field(*out, jz_id_of("amount"), &amount));
    return true;
  };
  jz_vm_register(vm, "spawn", spawn, nullptr);
  jz_vm_register(vm, "hit", hit, nullptr);

  CHECK_FALSE(exec(script + "spawn();"));
  CHECK_FALSE(exec(script + "hit();"));
}

TEST_CASE_FIXTURE(machine, "the result must have the declared type")
{
  auto same = [](jz_vm*, const jz_value* args, size_t, jz_value* out, void*) {
    *out = jz_retain(args[0]);
    return true;
  };
  jz_vm_register(vm, "convert", same, nullptr);

  const std::string convert = R"(
    struct Player { hp: int = 100 }
    external convert<T, U>(value: T) -> U;
  )";
  CHECK(exec(convert + "expect(convert<int, ?int>(1) == 1);"));
  CHECK(exec(convert + "expect(convert<?Player, Player>(Player {}).hp == 100);"));
  CHECK_FALSE(exec(convert + "convert<int, string>(1);"));
  CHECK(exec(convert + R"(
    let ages = ["Ada": 36];
    expect(convert<[string: int], ?[string: int]>(ages) == ages);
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
  jz_vm_set_loader(vm, load, &calls);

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

  jz_vm_set_loader(vm, nullptr, nullptr);
  CHECK(exec(R"(import json; expect(json.encode([1]) == "[1]");)"));
}

TEST_CASE_FIXTURE(machine, "functions with the same id aren't mixed up")
{
  const char* first = "nhl4frcjz6gl7f";
  const char* second = "n7534wrcpiesha";
  REQUIRE(jz_id_of(first) == jz_id_of(second));

  auto count = [](jz_vm*, const jz_value*, size_t, jz_value*, void* user) {
    ++*static_cast<int*>(user);
    return true;
  };
  int calls[2] = {0, 0};
  REQUIRE(jz_vm_register(vm, first, count, &calls[0]));
  CHECK_FALSE(exec("external n7534wrcpiesha(); n7534wrcpiesha();"));
  REQUIRE(jz_vm_register(vm, second, count, &calls[1]));
  CHECK(exec("external nhl4frcjz6gl7f(); nhl4frcjz6gl7f();"));
  CHECK(calls[0] == 1);
  CHECK(calls[1] == 0);
  CHECK(exec("external n7534wrcpiesha(); n7534wrcpiesha();"));
  CHECK(calls[0] == 1);
  CHECK(calls[1] == 1);
}

TEST_CASE("scripts must be valid UTF-8")
{
  const char* valid[] = {
    "\xEF\xBB\xBF", /* Only a byte order mark */
    "\xEF\xBB\xBFlet x = 1;",
    "// \x7F \xC2\x80 \xDF\xBF",
    "// \xE0\xA0\x80 \xED\x9F\xBF \xEE\x80\x80 \xEF\xBF\xBF",
    "// \xF0\x90\x80\x80 \xF4\x8F\xBF\xBF",
  };
  for (const char* script : valid) {
    CHECK_MESSAGE(jz_exec(script), script);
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
    CHECK_MESSAGE(!jz_exec(script), script);
  }
}

int
main(int argc, char** argv)
{
  if (!jz_init()) {
    return 1;
  }

  int status = doctest::Context(argc, argv).run();
  jz_shutdown();
  return status;
}
