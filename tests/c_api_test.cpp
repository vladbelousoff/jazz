/* What jz.hpp hides: references, incomplete values and the loader */
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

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

static const char generic_enum[] = R"(
  enum Option<T> { None, Some(value: T) }
  external f(from: Option<[int]>) -> Option<string>;
  f(Option.None);
)";

static bool
make_none(jz_script* script, const jz_value*, size_t, jz_value* out, void*)
{
  return jz_new_enum(script, jz_id_of("Option"), jz_id_of("None"), out);
}

TEST_CASE_FIXTURE(machine, "a type can name the ones of a generic enum")
{
  for (const char* type : {"(Option<[int]>) -> Option<string>", "(Option) -> Option",
                           "( Option < [int] > ) -> Option<string>",
                           "(Option<[?int]>) -> Option<string>"}) {
    CAPTURE(type);
    REQUIRE(jz_vm_register(vm, "f", type, make_none, nullptr, nullptr));
    CHECK(exec(generic_enum));
  }
}

TEST_CASE_FIXTURE(machine, "the types of a generic enum have to fit")
{
  for (const char* type : {"(Option<int>) -> Option<string>", "(Option<[int]>) -> Option<?string>",
                           "(Option<[int], int>) -> Option", "([int<string>]) -> Option",
                           "(Option<[int]) -> Option", "(Option<>) -> Option"}) {
    CAPTURE(type);
    REQUIRE(jz_vm_register(vm, "f", type, make_none, nullptr, nullptr));
    CHECK_FALSE(exec(generic_enum));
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

struct loaded_script : machine
{
  jz_script* script = nullptr;

  ~loaded_script() { jz_script_release(script); }

  void
  load(const std::string& text)
  {
    script = jz_script_load_text(vm, nullptr, text.data(), text.size());
    REQUIRE(script);
  }
};

TEST_CASE_FIXTURE(loaded_script, "a handle gives its pointer back")
{
  load("external struct Texture;");
  jz_value handle;
  void* pointer;
  REQUIRE(jz_new_handle(script, jz_id_of("Texture"), vm, nullptr, &handle));
  CHECK(jz_get_handle(handle, jz_id_of("Texture"), &pointer));
  CHECK(pointer == vm);
  jz_release(handle);
}

TEST_CASE_FIXTURE(loaded_script, "a handle has only its own type and no fields")
{
  load("external struct Texture;");
  jz_value handle, field;
  void* pointer;
  REQUIRE(jz_new_handle(script, jz_id_of("Texture"), vm, nullptr, &handle));
  CHECK_FALSE(jz_get_handle(handle, jz_id_of("Sound"), &pointer));
  CHECK_FALSE(jz_get_field(handle, jz_id_of("width"), &field));
  jz_release(handle);
}

TEST_CASE_FIXTURE(loaded_script, "a released handle is noticed")
{
  load("external struct Texture;");
  jz_value handle;
  void* pointer;
  REQUIRE(jz_new_handle(script, jz_id_of("Texture"), vm, nullptr, &handle));
  jz_release(handle);
  CHECK_FALSE(jz_get_handle(handle, jz_id_of("Texture"), &pointer));
}

TEST_CASE_FIXTURE(loaded_script, "a shared handle needs an owner")
{
  load("external struct Texture;");
  auto release = [](void*) {};
  jz_value handle;
  CHECK_FALSE(jz_new_shared_handle(script, jz_id_of("Texture"), vm, nullptr, release, &handle));
}

TEST_CASE_FIXTURE(loaded_script, "another handle has no owner")
{
  load("external struct Texture;");
  jz_value handle;
  void* owner;
  REQUIRE(jz_new_handle(script, jz_id_of("Texture"), vm, nullptr, &handle));
  CHECK_FALSE(jz_get_handle_owner(handle, jz_id_of("Texture"), &owner));
  jz_release(handle);
}

TEST_CASE_FIXTURE(loaded_script, "a shared handle gives its owner back, and releases it")
{
  load("external struct Texture;");
  int releases = 0;
  auto release = [](void* owner) { ++*static_cast<int*>(owner); };
  jz_value handle;
  void* found;
  REQUIRE(jz_new_shared_handle(script, jz_id_of("Texture"), vm, &releases, release, &handle));
  CHECK(jz_get_handle(handle, jz_id_of("Texture"), &found));
  CHECK(found == vm);
  CHECK(jz_get_handle_owner(handle, jz_id_of("Texture"), &found));
  CHECK(found == &releases);
  CHECK_FALSE(jz_get_handle_owner(handle, jz_id_of("Sound"), &found));
  CHECK(releases == 0);
  jz_release(handle);
  CHECK(releases == 1);
}

TEST_CASE_FIXTURE(machine, "shared handles of the same object are equal")
{
  auto load = [](jz_script* script, const jz_value*, size_t, jz_value* out, void* user) {
    return jz_new_shared_handle(script, jz_id_of("Texture"), script, user, [](void*) {}, out);
  };
  jz_vm_register(vm, "load", nullptr, load, vm, nullptr);
  CHECK(exec("external struct Texture; external load() -> Texture; expect(load() == load());"));
}

static jz_value
string(const char* text)
{
  jz_value out;
  REQUIRE(jz_new_string(text, std::strlen(text), &out));
  return out;
}

static int32_t
int_of(jz_value value)
{
  int32_t number = 0;
  CHECK(jz_get_int(value, &number));
  return number;
}

struct dictionary
{
  jz_value dict, key, value;

  dictionary() { REQUIRE(jz_new_dict(&dict)); }

  ~dictionary() { jz_release(dict); }
};

TEST_CASE_FIXTURE(dictionary, "a dictionary keeps its order")
{
  CHECK(jz_dict_put(&dict, string("b"), jz_int(1)));
  CHECK(jz_dict_put(&dict, string("a"), string("text")));
  const char* text;
  REQUIRE(jz_get_entry_at(dict, 0, &key, &value));
  CHECK(jz_get_string(key, &text, nullptr));
  CHECK(std::string(text) == "b");
  CHECK(int_of(value) == 1);
}

TEST_CASE_FIXTURE(dictionary, "a dictionary has no entry after its end")
{
  CHECK_FALSE(jz_get_entry_at(dict, 0, &key, &value));
  CHECK(jz_dict_put(&dict, string("a"), jz_int(1)));
  CHECK_FALSE(jz_get_entry_at(dict, 1, &key, &value));
}

TEST_CASE_FIXTURE(dictionary, "a key that exists keeps its place")
{
  size_t count;
  CHECK(jz_dict_put(&dict, string("b"), jz_int(1)));
  CHECK(jz_dict_put(&dict, string("a"), string("old")));
  CHECK(jz_dict_put(&dict, string("b"), jz_int(2)));
  CHECK(jz_get_count(dict, &count));
  CHECK(count == 2);
  REQUIRE(jz_get_entry_at(dict, 0, &key, &value));
  CHECK(int_of(value) == 2);
}

TEST_CASE_FIXTURE(dictionary, "changing a shared dictionary makes a copy")
{
  CHECK(jz_dict_put(&dict, string("a"), jz_int(1)));
  jz_value old = jz_retain(dict);
  CHECK(jz_dict_put(&dict, string("a"), jz_int(2)));
  REQUIRE(jz_get_entry_at(old, 0, &key, &value));
  CHECK(int_of(value) == 1);
  jz_release(old);
}

TEST_CASE_FIXTURE(dictionary, "a key of another type doesn't fit, and its value is released")
{
  CHECK_FALSE(jz_dict_put(&dict, jz_null(), string("value")));
  CHECK_FALSE(jz_dict_put(&dict, jz_float(1), string("value")));
  CHECK(jz_dict_put(&dict, string("a"), jz_int(1)));
  CHECK_FALSE(jz_dict_put(&dict, jz_int(1), string("value")));
}

TEST_CASE_FIXTURE(dictionary, "a value is found by its key")
{
  jz_value one = string("one");
  CHECK_FALSE(jz_get_entry(dict, one, &value));
  CHECK(jz_dict_put(&dict, jz_retain(one), jz_int(1)));
  REQUIRE(jz_get_entry(dict, one, &value));
  CHECK(int_of(value) == 1);
  CHECK_FALSE(jz_get_entry(one, one, &value));
  jz_release(one);
}

TEST_CASE_FIXTURE(dictionary, "a key of another type isn't found")
{
  CHECK(jz_dict_put(&dict, string("one"), jz_int(1)));
  CHECK_FALSE(jz_get_entry(dict, jz_int(1), &value));
  CHECK_FALSE(jz_get_entry(dict, jz_null(), &value));
}

TEST_CASE("an array isn't a dictionary")
{
  jz_value array, key, value;
  REQUIRE(jz_new_array(&array));
  CHECK_FALSE(jz_dict_put(&array, string("a"), string("value")));
  CHECK_FALSE(jz_get_entry(array, jz_int(0), &value));
  CHECK_FALSE(jz_get_entry_at(array, 0, &key, &value));
  jz_release(array);
}

static const char types[] = R"(
  struct Point { x: int, y: int }
  struct Node { next: ?Node }
  enum Event { Hit(amount: int), Died }
  external struct Image;
)";

TEST_CASE_FIXTURE(loaded_script, "a script knows its types")
{
  load(types);
  for (const char* name : {"Point", "Node", "Event", "Image"}) {
    CAPTURE(name);
    CHECK(jz_script_has_type(script, jz_id_of(name)));
  }
  for (const char* name : {"Nope", "x", "Hit", "int", ""}) {
    CAPTURE(name);
    CHECK_FALSE(jz_script_has_type(script, jz_id_of(name)));
  }
}

TEST_CASE_FIXTURE(loaded_script, "a struct knows its type and its fields")
{
  load(types);
  jz_value point, field;
  jz_name name;
  REQUIRE(jz_new_struct(script, jz_id_of("Point"), &point));
  CHECK(jz_set_field(&point, jz_id_of("x"), jz_int(1)));
  CHECK(jz_set_field(&point, jz_id_of("y"), jz_int(2)));
  REQUIRE(jz_get_type(point, &name));
  CHECK(std::string(name.text) == "Point");
  CHECK(name.id == jz_id_of("Point"));
  REQUIRE(jz_get_field_at(point, 1, &name, &field));
  CHECK(std::string(name.text) == "y");
  CHECK(name.id == jz_id_of("y"));
  CHECK(int_of(field) == 2);
  CHECK_FALSE(jz_get_field_at(point, 2, &name, &field));
  CHECK_FALSE(jz_get_field_at(point, SIZE_MAX, &name, &field));
  jz_release(point);
}

TEST_CASE_FIXTURE(loaded_script, "a field that isn't set can't be read")
{
  load(types);
  jz_value point, field;
  jz_name name;
  REQUIRE(jz_new_struct(script, jz_id_of("Point"), &point));
  CHECK_FALSE(jz_get_field_at(point, 0, &name, &field));
  CHECK_FALSE(jz_get_field(point, jz_id_of("x"), &field));
  jz_release(point);
}

TEST_CASE_FIXTURE(loaded_script, "a struct has no member and no items")
{
  load(types);
  jz_value point;
  jz_name name;
  size_t count;
  REQUIRE(jz_new_struct(script, jz_id_of("Point"), &point));
  CHECK_FALSE(jz_get_member(point, &name));
  CHECK_FALSE(jz_get_count(point, &count));
  jz_release(point);
}

TEST_CASE_FIXTURE(loaded_script, "an enum knows its type and its member")
{
  load(types);
  jz_value event, field;
  jz_name name;
  REQUIRE(jz_new_enum(script, jz_id_of("Event"), jz_id_of("Died"), &event));
  REQUIRE(jz_get_type(event, &name));
  CHECK(std::string(name.text) == "Event");
  REQUIRE(jz_get_member(event, &name));
  CHECK(name.id == jz_id_of("Died"));
  CHECK_FALSE(jz_get_field_at(event, 0, &name, &field));
}

TEST_CASE_FIXTURE(loaded_script, "a handle knows its type")
{
  load(types);
  jz_value image;
  jz_name name;
  REQUIRE(jz_new_handle(script, jz_id_of("Image"), vm, nullptr, &image));
  REQUIRE(jz_get_type(image, &name));
  CHECK(std::string(name.text) == "Image");
  jz_release(image);
}

TEST_CASE("simple values have no named type")
{
  jz_name name;
  CHECK_FALSE(jz_get_type(jz_int(1), &name));
  CHECK_FALSE(jz_get_member(jz_null(), &name));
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

static const char unfinished[] = R"(
  struct Player { name: string, hp: int = 100 }
  enum Event { Hit(amount: int), Died }
  external make() -> ?Player;
  external hit() -> Event;
)";

TEST_CASE_FIXTURE(machine, "the host has to set every field of a struct")
{
  auto make = [](jz_script* script, const jz_value*, size_t, jz_value* out, void*) {
    return jz_new_struct(script, jz_id_of("Player"), out)
        && jz_set_field(out, jz_id_of("name"), string("Ada"));
  };
  jz_vm_register(vm, "make", nullptr, make, nullptr, nullptr);
  jz_vm_register(vm, "hit", nullptr, make, nullptr, nullptr);
  CHECK_FALSE(exec(std::string(unfinished) + "make();"));
}

TEST_CASE_FIXTURE(machine, "the host has to set every value of an enum")
{
  auto hit = [](jz_script* script, const jz_value*, size_t, jz_value* out, void*) {
    return jz_new_enum(script, jz_id_of("Event"), jz_id_of("Hit"), out);
  };
  jz_vm_register(vm, "make", nullptr, hit, nullptr, nullptr);
  jz_vm_register(vm, "hit", nullptr, hit, nullptr, nullptr);
  CHECK_FALSE(exec(std::string(unfinished) + "hit();"));
}

TEST_CASE_FIXTURE(loaded_script, "an enum needs a member of the script")
{
  load(types);
  jz_value event;
  CHECK_FALSE(jz_new_enum(script, jz_id_of("Event"), jz_id_of("Missing"), &event));
  CHECK_FALSE(jz_new_enum(script, jz_id_of("Missing"), jz_id_of("Hit"), &event));
}

struct converting_machine : machine
{
  converting_machine()
  {
    auto same = [](jz_script*, const jz_value* args, size_t, jz_value* out, void*) {
      *out = jz_retain(args[0]);
      return true;
    };
    jz_vm_register(vm, "convert", nullptr, same, nullptr, nullptr);
  }

  bool
  convert(const std::string& script)
  {
    return exec("struct Player { hp: int = 100 } external convert<T, U>(value: T) -> U;" + script);
  }
};

TEST_CASE_FIXTURE(converting_machine, "a result can be optional")
{
  CHECK(convert("expect(convert::<int, ?int>(1) == 1);"));
  CHECK(convert("expect(convert::<?Player, Player>(Player {}).hp == 100);"));
}

TEST_CASE_FIXTURE(converting_machine, "a result can be a dictionary")
{
  CHECK(convert(R"(
    let ages = ["Ada": 36];
    expect(convert::<[string: int], ?[string: int]>(ages) == ages);
  )"));
}

TEST_CASE_FIXTURE(converting_machine, "a result needs the declared type")
{
  CHECK_FALSE(convert("convert::<int, string>(1);"));
}

TEST_CASE_FIXTURE(converting_machine, "a result can be a closure")
{
  CHECK(exec(R"(
    external convert(f: (int) -> int) -> (int) -> int;
    adder(bonus: int) -> (int) -> int {
      let add = convert((n: int) => n + bonus);
      return add;
    }
    expect(adder(5)(1) == 6);
  )"));
}

TEST_CASE_FIXTURE(converting_machine, "a closure needs the declared type")
{
  CHECK_FALSE(exec(R"(
    external convert(f: () -> int) -> () -> string;
    convert(() => 1);
  )"));
}

struct loading_machine : machine
{
  int calls = 0;

  loading_machine()
  {
    auto load = [](jz_source* source, const char* path, void* user) {
      ++*static_cast<int*>(user);
      const std::string name = path;
      if (name == "game/text.jz") {
        const char text[] = "export one() -> int { return 1; } not a part of it";
        return jz_source_set(source, text, std::strlen(text) - 17);
      }
      if (name == "copy.jz") {
        return jz_source_read(source, "json.jz");
      }
      return name == "syntax.jz" ? jz_source_read(source, path)
                                 : name == "empty.jz"; /* Without a text */
    };
    jz_vm_set_loader(vm, load, &calls, nullptr);
  }
};

TEST_CASE_FIXTURE(loading_machine, "a loader is asked once for each file")
{
  CHECK(exec("import game.text; import game.text; expect(one() == 1);"));
  CHECK(calls == 1);
}

TEST_CASE_FIXTURE(loading_machine, "a loader can refuse a file")
{
  CHECK_FALSE(exec("import json;"));
}

TEST_CASE_FIXTURE(loading_machine, "a loader has to set a text")
{
  CHECK_FALSE(exec("import empty;"));
}

TEST_CASE_FIXTURE(loading_machine, "a loader also decides what `parseFile` can read")
{
  CHECK(exec(R"(
    import syntax;
    expect(match parseFile("game/text.jz") { Ok(_) => true, _ => false });
    expect(match parseFile("json.jz") { Ok(_) => false, _ => true });
  )"));
}

TEST_CASE_FIXTURE(loading_machine, "another file can't pretend to be the library")
{
  CHECK_FALSE(exec("import copy;"));
}

TEST_CASE_FIXTURE(loading_machine, "without its loader, a machine reads files again")
{
  jz_vm_set_loader(vm, nullptr, nullptr, nullptr);
  CHECK(exec(R"(import json; expect(json.encode([1]) == "[1]");)"));
}

TEST_CASE_FIXTURE(loaded_script, "imports start next to the script")
{
  script = jz_script_load(vm, TESTS "/paths/scripts/hello.jz");
  REQUIRE(script);
  jz_value function, result;
  const char* text = "";
  REQUIRE(jz_script_find(script, "hello", "() -> string", &function));
  REQUIRE(jz_call(function, nullptr, 0, &result));
  jz_get_string(result, &text, nullptr);
  CHECK(std::string(text) == "next to the script, next to the script!");
  jz_release(result);
}

TEST_CASE_FIXTURE(loaded_script, "the file of a text is only for reports")
{
  const char text[] = "import greeting;";
  CHECK_FALSE(jz_script_load_text(vm, TESTS "/paths/scripts/hello.jz", text,
                                  sizeof(text) - 1));
}

TEST_CASE_FIXTURE(loaded_script, "a loader gets the same paths for every script, and knows imports")
{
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

struct world_script : loaded_script
{
  jz_value start, add, fail, world;

  world_script()
  {
    load(R"(
      struct World { names: [string] = [] }
      start() -> World { return World {}; }
      add(world: World, name: string) -> World {
        return World { ..world, names: [..world.names, name] };
      }
      fail(names: [string]) -> int { return names[5].length(); }
    )");
    REQUIRE(jz_script_find(script, "start", nullptr, &start));
    REQUIRE(jz_script_find(script, "add", nullptr, &add));
    REQUIRE(jz_script_find(script, "fail", nullptr, &fail));
    REQUIRE(jz_call(start, nullptr, 0, &world));
  }

  ~world_script() { jz_release(world); }
};

TEST_CASE_FIXTURE(machine, "the length of a text decides where it ends")
{
  const char text[] = "let a = 1; not a part of it";
  jz_script* script = jz_script_load_text(vm, nullptr, text, 10);
  CHECK(script);
  jz_script_release(script);
}

TEST_CASE_FIXTURE(world_script, "a function is found by its name")
{
  jz_value missing;
  CHECK(jz_get_kind(start) == JZ_KIND_FUNCTION);
  CHECK_FALSE(jz_script_find(script, "missing", nullptr, &missing));
}

TEST_CASE_FIXTURE(world_script, "an array grows in place while only the host has it")
{
  const char* first = nullptr;
  for (int i = 0; i < 100; ++i) {
    jz_value args[2] = {world, string("Ada")};
    REQUIRE(jz_call(add, args, 2, &world));
    jz_value names, item;
    size_t count;
    const char* text;
    REQUIRE(jz_get_field(world, jz_id_of("names"), &names));
    CHECK((jz_get_count(names, &count) && count == size_t(i) + 1));
    REQUIRE(jz_get_item(names, 0, &item));
    REQUIRE(jz_get_string(item, &text, nullptr));
    first = first ? first : text;
    CHECK(first == text);
  }
}

TEST_CASE_FIXTURE(world_script, "a call needs the right arguments, and releases them anyway")
{
  jz_value many[2] = {string("a"), string("b")};
  CHECK_FALSE(jz_call(fail, many, 2, nullptr));
  jz_value wrong[2] = {jz_retain(world), jz_int(1)};
  CHECK_FALSE(jz_call(add, wrong, 2, nullptr));
}

TEST_CASE_FIXTURE(world_script, "only a function can be called")
{
  jz_value arg = jz_retain(world);
  CHECK_FALSE(jz_call(jz_int(1), &arg, 1, nullptr));
}

TEST_CASE_FIXTURE(world_script, "a call can stop with an error")
{
  jz_value few;
  REQUIRE(jz_new_array(&few));
  CHECK_FALSE(jz_call(fail, &few, 1, nullptr));
}

TEST_CASE_FIXTURE(world_script, "the result of a call isn't needed")
{
  jz_value names;
  REQUIRE(jz_new_array(&names));
  for (int i = 0; i < 6; ++i) {
    REQUIRE(jz_array_push(&names, string("Ada")));
  }
  CHECK(jz_call(fail, &names, 1, nullptr));
}

TEST_CASE("every kind of simple value is told apart")
{
  CHECK(jz_get_kind(jz_null()) == JZ_KIND_NULL);
  CHECK(jz_get_kind(jz_bool(false)) == JZ_KIND_BOOL);
  CHECK(jz_get_kind(jz_int(0)) == JZ_KIND_INT);
  CHECK(jz_get_kind(jz_float(0)) == JZ_KIND_FLOAT);
}

TEST_CASE_FIXTURE(machine, "every kind of value in a script is told apart")
{
  auto kind = [](jz_script*, const jz_value* args, size_t, jz_value* out, void*) {
    *out = jz_int(jz_get_kind(args[0]));
    return true;
  };
  auto load = [](jz_script* script, const jz_value*, size_t, jz_value* out, void*) {
    return jz_new_handle(script, jz_id_of("Texture"), script, nullptr, out);
  };
  jz_vm_register(vm, "kind", nullptr, kind, nullptr, nullptr);
  jz_vm_register(vm, "load", nullptr, load, nullptr, nullptr);
  const struct
  {
    const char* value;
    jz_kind kind;
  } values[] = {
    {"\"a\"", JZ_KIND_STRING},
    {"[1]", JZ_KIND_ARRAY},
    {"[1: 2]", JZ_KIND_DICT},
    {"Point {}", JZ_KIND_STRUCT},
    {"Event.Died", JZ_KIND_ENUM},
    {"Event.Hit(1)", JZ_KIND_ENUM},
    {"load()", JZ_KIND_HANDLE},
    {"() => 1", JZ_KIND_FUNCTION},
  };
  for (const auto& one : values) {
    CAPTURE(one.value);
    CHECK(exec(R"(
      external struct Texture;
      external load() -> Texture;
      external kind<T>(value: T) -> int;
      struct Point { x: int = 0 }
      enum Event { Hit(amount: int), Died }
      expect(kind()" + std::string(one.value) + ") == " + std::to_string(one.kind) + ");"));
  }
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
}

TEST_CASE_FIXTURE(loaded_script, "a function is only found with a type that fits")
{
  load("half(n: int) -> ?int { return n / 2; }");
  jz_value half;
  CHECK(jz_script_find(script, "half", "(int) -> ?int", &half));
  CHECK_FALSE(jz_script_find(script, "half", "(int) -> int", &half));
  CHECK_FALSE(jz_script_find(script, "half", "(?int) -> ?int", &half));
}

struct reports
{
  int count = 0;
  int releases = 0;
  std::string text;

  static void
  add(const jz_report* report, void* user)
  {
    auto* self = static_cast<reports*>(user);
    ++self->count;
    self->text = report->text;
    CHECK(report->file == nullptr);
    CHECK(report->line == 1);
  }

  static void
  release(void* user) { ++static_cast<reports*>(user)->releases; }
};

TEST_CASE_FIXTURE(machine, "problems go to a reporter")
{
  reports seen;
  jz_vm_set_reporter(vm, reports::add, &seen, reports::release);
  CHECK_FALSE(run(vm, "let = 1;"));
  CHECK(seen.count == 1);
  CHECK(seen.text == "Error at 1:5: Expected a name after `let`");
  jz_vm_set_reporter(vm, nullptr, nullptr, nullptr);
}

TEST_CASE_FIXTURE(machine, "a reporter is released when it is replaced")
{
  reports seen;
  jz_vm_set_reporter(vm, reports::add, &seen, reports::release);
  CHECK(seen.releases == 0);
  jz_vm_set_reporter(vm, nullptr, nullptr, nullptr);
  CHECK(seen.releases == 1);
  CHECK_FALSE(run(vm, "let = 1;"));
  CHECK(seen.count == 0);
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

TEST_CASE_FIXTURE(machine, "a script can have any valid UTF-8")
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
}

TEST_CASE_FIXTURE(machine, "a script can't have invalid UTF-8")
{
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
