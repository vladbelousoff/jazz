/* Uses every function of jz.h, so that this links only when all are C ones */
#include "jz.h"

#include <cstdio>
#include <memory>
#include <string>

struct texture
{
  std::string path;
  int32_t width;
};

static int live_textures = 0;

static bool
texture_load(jz_vm* vm,
             const jz_value* args,
             size_t arg_count,
             jz_value* result,
             void*)
{
  const char* path;
  size_t length;
  if (arg_count != 1 || !jz_get_string(args[0], &path, &length)) {
    return false;
  }

  std::unique_ptr<texture> image(new texture{std::string(path, length), 64});
  ++live_textures;
  auto release = [](void* pointer) {
    delete static_cast<texture*>(pointer);
    --live_textures;
  };
  if (!jz_new_handle(vm, jz_id_of("Texture"), image.get(), release, result)) {
    --live_textures;
    return false;
  }

  image.release();
  return true;
}

static bool
texture_width(jz_vm*,
              const jz_value* args,
              size_t arg_count,
              jz_value* result,
              void*)
{
  void* pointer;
  if (arg_count != 1
      || !jz_get_handle(args[0], jz_id_of("Texture"), &pointer)) {
    return false;
  }

  *result = jz_int(static_cast<texture*>(pointer)->width);
  return true;
}

static bool
make_player(jz_vm* vm,
            const jz_value*,
            size_t,
            jz_value* result,
            void*)
{
  jz_value name;
  jz_value scores;
  return jz_new_struct(vm, jz_id_of("Player"), result)
      && jz_new_string("Ada", 3, &name)
      && jz_set_field(result, jz_id_of("name"), name)
      && jz_set_field(result, jz_id_of("speed"), jz_float(1.5f))
      && jz_set_field(result, jz_id_of("alive"), jz_bool(true))
      && jz_set_field(result, jz_id_of("target"), jz_null())
      && jz_new_array(&scores)
      && jz_array_push(&scores, jz_int(7))
      && jz_set_field(result, jz_id_of("scores"), scores);
}

static bool
check_player(jz_vm* vm,
             const jz_value* args,
             size_t arg_count,
             jz_value* result,
             void* user)
{
  jz_value speed, alive, target, scores, score;
  float number;
  bool flag;
  size_t length;
  int32_t integer;
  if (arg_count != 1
      || !jz_get_field(args[0], jz_id_of("speed"), &speed)
      || !jz_get_float(speed, &number) || number != 1.5f
      || !jz_get_field(args[0], jz_id_of("alive"), &alive)
      || !jz_get_bool(alive, &flag) || !flag
      || !jz_get_field(args[0], jz_id_of("target"), &target)
      || !jz_is_null(target)
      || !jz_get_field(args[0], jz_id_of("scores"), &scores)
      || !jz_get_length(scores, &length) || length != 1
      || !jz_get_item(scores, 0, &score)
      || !jz_get_int(score, &integer) || integer != 7) {
    jz_vm_error(vm, "Unexpected player, %d", 1);
    return false;
  }

  jz_release(jz_retain(args[0]));
  *result = jz_retain(args[0]);
  ++*static_cast<int*>(user);
  return true;
}

static bool
check(bool ok, const char* what)
{
  if (!ok) {
    std::fprintf(stderr, "Failed: %s\n", what);
  }

  return ok;
}

static bool
load(jz_source* source, const char* path, void* user)
{
  ++*static_cast<int*>(user);
  std::string name(path);
  if (name == "game/text.jz") {
    const char text[] = "package game; export text() -> string { return \"a\"; }"
                        "not a part of it";
    return jz_source_set(source, text, sizeof(text) - 1 - 16);
  }
  if (name == "empty.jz") {
    return true; /* Without a text */
  }

  if (name == "syntax.jz") {
    return jz_source_read(source, path);
  }

  return name == "library.jz" && jz_source_read(source, "json.jz");
}

static bool
check_loader(jz_vm* vm)
{
  int calls = 0;
  jz_vm_set_loader(vm, load, &calls);
  bool ok = check(jz_vm_exec(vm, "import game.text; import game.text;\n"
                                 "let a: string = game.text();"),
                  "a loader provides the text");
  ok &= check(calls == 1, "each file is loaded once");
  ok &= check(jz_vm_exec(vm, "import syntax;\n"
                             "let a = match parseFile(\"game/text.jz\") {\n"
                             "  Ok(_) => 1, Failed(_) => 1 / 0 };\n"
                             "let b = match parseFile(\"lib/syntax.jz\") {\n"
                             "  Ok(_) => 1 / 0, Failed(_) => 1 };"),
              "scripts parse the files of the loader");
  ok &= check(!jz_vm_exec(vm, "import json;"), "a loader can miss a file");
  ok &= check(!jz_vm_exec(vm, "import empty;"), "a loader must set a text");
  ok &= check(!jz_vm_exec(vm, "import library;"),
              "a file can't pretend to be the library");
  jz_vm_set_loader(vm, nullptr, nullptr);
  ok &= check(jz_vm_exec(vm, "import json; println(json.encode([1]));"),
              "the default loader is back");
  return ok;
}

static int
host_main(int, char**)
{
  std::unique_ptr<jz_vm, decltype(&jz_vm_free)> vm(jz_vm_new(), jz_vm_free);
  if (!vm) {
    return 1;
  }

  int checks = 0;
  bool ok = jz_vm_register(vm.get(), "loadTexture", texture_load, nullptr)
         && jz_vm_register(vm.get(), "Texture.width", texture_width, nullptr)
         && jz_vm_register(vm.get(), "makePlayer", make_player, nullptr)
         && jz_vm_register(vm.get(), "checkPlayer", check_player, &checks);

  const char* script =
    "external struct Texture;\n"
    "struct Texture impl { external width() -> int; }\n"
    "struct Player {\n"
    "  name: string,\n"
    "  speed: float,\n"
    "  alive: bool,\n"
    "  target: ?string,\n"
    "  scores: [int],\n"
    "}\n"
    "external loadTexture(path: string) -> Texture;\n"
    "external makePlayer() -> Player;\n"
    "external checkPlayer(player: Player) -> Player;\n"
    "println(loadTexture(\"hero.png\").width());\n"
    "println(checkPlayer(makePlayer()).name);\n";
  ok &= check(jz_vm_exec(vm.get(), script), "the script runs");
  ok &= check(checks == 1, "the player is checked");
  ok &= check(live_textures == 0, "the texture is released");

  ok &= check(jz_exec("println(1);"), "jz_exec");
  ok &= check(jz_dump_ast("println(1);"), "jz_dump_ast");
  ok &= check(jz_vm_dump_bytecode(vm.get(), "println(1);"),
              "jz_vm_dump_bytecode");
  ok &= check_loader(vm.get());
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
