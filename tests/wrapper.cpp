/* Uses jz.hpp without exceptions and RTTI */
#include "jz.hpp"

#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#if defined(__cpp_exceptions) || defined(__cpp_rtti)
#error "This test has to be built without exceptions and RTTI"
#endif

struct vec2
{
  float x;
  float y;
};

struct player
{
  std::string name;
  vec2 position;
  std::vector<int32_t> scores;
  std::optional<std::string> target;
  bool alive;
};

/* Declares a field that the script doesn't have */
struct outdated
{
  int32_t hp;
  int32_t mana;
};

class texture
{
public:
  explicit texture(std::string path) : path_(std::move(path)) { ++live; }

  ~texture() { --live; }

  texture(const texture&) = delete;
  texture&
  operator=(const texture&) = delete;

  const std::string&
  path() const { return path_; }

  void
  resize(int32_t new_width) noexcept { width = new_width; }

  static inline int live = 0;
  int32_t width = 64;

private:
  std::string path_;
};

struct sound
{
  int plays = 0;
};

enum class state
{
  idle,
  running,
  unknown, /* The script doesn't have it */
  unlisted,
};

struct hit
{
  int32_t amount;
  vec2 at;
};

struct say
{
  std::string text;
};

struct died
{};

using event = std::variant<died, hit, say>;

/* Declares a value that the script doesn't have */
struct old_hit
{
  int32_t damage;
};

using old_event = std::variant<old_hit>;

template <>
inline constexpr auto jz::type_of<vec2> =
  jz::as_struct("Vec2", jz::field("x", &vec2::x), jz::field("y", &vec2::y));

template <>
inline constexpr auto jz::type_of<player> = jz::as_struct(
  "Player", jz::field("name", &player::name),
  jz::field("position", &player::position),
  jz::field("scores", &player::scores), jz::field("target", &player::target),
  jz::field("alive", &player::alive));

template <>
inline constexpr auto jz::type_of<outdated> = jz::as_struct(
  "Old", jz::field("hp", &outdated::hp), jz::field("mana", &outdated::mana));

template <>
inline constexpr auto jz::type_of<texture> = jz::as_handle("Texture");

template <>
inline constexpr auto jz::type_of<sound> = jz::as_handle("Sound");

template <>
inline constexpr auto jz::type_of<state> = jz::as_enum(
  "State", jz::member("Idle", state::idle),
  jz::member("Running", state::running), jz::member("Unknown", state::unknown));

template <>
inline constexpr auto jz::type_of<event> = jz::as_enum(
  "Event",
  jz::member<hit>("Hit", jz::field("amount", &hit::amount),
                  jz::field("at", &hit::at)),
  jz::member<say>("Say", jz::field("text", &say::text)),
  jz::member<died>("Died"));

template <>
inline constexpr auto jz::type_of<old_event> = jz::as_enum(
  "Event", jz::member<old_hit>("Hit", jz::field("damage", &old_hit::damage)));

static_assert(jz::readable<state> && jz::writable<state>);
static_assert(jz::readable<event> && jz::writable<event>);
static_assert(jz::readable<std::vector<std::optional<event>>>);
static_assert(!jz::readable<std::variant<int32_t>>);
static_assert(jz::readable<player> && jz::writable<player>);
static_assert(jz::readable<const texture*> && !jz::writable<const texture*>);
static_assert(jz::writable<std::vector<std::unique_ptr<texture>>>);
static_assert(!jz::readable<std::unique_ptr<texture>>);
static_assert(!jz::readable<texture> && !jz::readable<char>);

static_assert(jz::id("Hit") == "Hit" && jz::id("Hit") != "Died");
static_assert(jz::id("Hit") == std::string_view("Hits").substr(0, 3));

static int failures = 0;

static void
check(bool ok, const char* what)
{
  if (!ok) {
    std::fprintf(stderr, "Failed: %s\n", what);
    ++failures;
  }
}

static int32_t
add(int32_t a, int32_t b)
{
  return a + b;
}

static void
check_functions(jz::vm& vm)
{
  int32_t score = 0;
  std::string log;
  check(vm.bind("add", add)
          && vm.bind("addScore", [&score](int32_t points) -> jz::result<int32_t> {
               if (points < 0) {
                 return jz::error("Can't add " + std::to_string(points));
               }
               return score += points;
             })
          && vm.bind("log", [&](std::string_view text) { log += text; })
          && vm.bind("count", [n = 0]() mutable noexcept { return ++n; })
          && vm.bind("check", [](bool ok) -> jz::result<void> {
               if (!ok) {
                 return jz::error("The check failed");
               }
               return {};
             }),
        "functions are bound");

  const std::string declarations =
    "external add(a: int, b: int) -> int;\n"
    "external addScore(points: int) -> int;\n"
    "external log(text: string);\n"
    "external count() -> int;\n"
    "external check(ok: bool);\n";
  check(vm.exec(declarations + "check(add(b: 1, a: 2) == 3);\n"
                               "check(addScore(10) == 10);\n"
                               "log(\"a\");\n"
                               "log(\"é\");\n"
                               "count();\n"
                               "check(count() == 2);\n"),
        "functions are called");
  check(score == 10 && log == "aé", "captures are changed");
  check(!vm.exec(declarations + "addScore(-1);"), "errors stop the script");
  check(!vm.exec(declarations + "check(false);"), "void results can fail");
  check(!vm.exec("external add(a: int) -> int; add(1);"),
        "the number of arguments is checked");
  check(!vm.exec("external add(a: int, b: float) -> int; add(1, 1.0);"),
        "the types of arguments are checked");

  auto counter = std::make_shared<int>(0);
  check(vm.bind("log", [counter](const std::string&) { ++*counter; }),
        "a function is replaced");
  check(vm.exec(declarations + "log(\"a\");"), "the new function is called");
  check(*counter == 1 && counter.use_count() == 2, "the vm owns the capture");
  check(vm.bind("log", [](std::string&&) {}) && counter.use_count() == 1,
        "the old function is destroyed");
}

static void
check_values(jz::vm& vm)
{
  check(vm.bind("small", [](uint8_t number) { return number; })
          && vm.bind("big", [] { return int64_t(1) << 40; })
          && vm.bind("half", [](double number) { return number / 2; })
          && vm.bind("literal", [] { return "text"; })
          && vm.bind("empty", [] { return std::string_view(); })
          && vm.bind("maybe",
                     [](std::optional<int32_t> number) -> std::optional<int32_t> {
                       return number ? std::optional(*number + 1) : std::nullopt;
                     })
          && vm.bind("invert",
                     [](std::vector<bool> flags) {
                       flags.flip();
                       return flags;
                     })
          && vm.bind("nested",
                     [](const std::vector<std::vector<std::string>>& rows) {
                       return rows;
                     })
          && vm.bind("same", [](jz::value any) { return any; })
          && vm.bind("describe", [](const jz::value& any) -> std::string {
               if (any.is_null()) {
                 return "null";
               }
               if (auto number = any.as<int32_t>()) {
                 return "int " + std::to_string(*number);
               }
               if (auto text = any.as<std::string_view>()) {
                 return "string " + std::string(*text);
               }
               if (auto hp = any.field<int32_t>("hp")) {
                 return "hp " + std::to_string(*hp);
               }
               if (auto size = any.size()) {
                 auto first = any.item(0);
                 bool past = any.item(*size).has_value();
                 return "array " + std::to_string(*size)
                      + (first && first->is_null() ? " null" : "")
                      + (past ? " broken" : "");
               }
               return "other";
             }),
        "conversions are bound");

  check(vm.exec("struct Enemy { hp: int = 100 }\n"
                "external check(ok: bool);\n"
                "external small(number: int) -> int;\n"
                "external half(number: float) -> float;\n"
                "external literal() -> string;\n"
                "external empty() -> string;\n"
                "external maybe(number: ?int) -> ?int;\n"
                "external invert(flags: [bool]) -> [bool];\n"
                "external nested(rows: [[string]]) -> [[string]];\n"
                "external same(items: [string: int]) -> [string: int];\n"
                "external describe<T>(value: T) -> string;\n"
                "check(small(255) == 255);\n"
                "check(half(3.0) == 1.5);\n"
                "check(literal() == \"text\");\n"
                "check(empty() == \"\");\n"
                "check(maybe(1) == 2);\n"
                "check(maybe(null) == null);\n"
                "check(invert([true, false]) == [false, true]);\n"
                "check(nested([[\"a\"], []]) == [[\"a\"], []]);\n"
                "let ages = [\"Ada\": 36];\n"
                "check(same(ages) == ages);\n"
                "check(describe(null) == \"null\");\n"
                "check(describe(1) == \"int 1\");\n"
                "check(describe(\"a\") == \"string a\");\n"
                "check(describe(Enemy {}) == \"hp 100\");\n"
                "check(describe([1, 2]) == \"array 2\");\n"
                "check(describe(1.5) == \"other\");\n"),
        "values are converted");
  check(!vm.exec("external small(number: int) -> int; small(256);"),
        "arguments out of range are rejected");
  check(!vm.exec("external big() -> int; big();"),
        "results out of range are rejected");

  check(vm.bind("typeName",
                [&vm] {
                  return vm.type_arg(0) == "[int]"
                         ? std::string(*vm.type_arg_name(0))
                         : "none";
                })
          && vm.exec("external typeName<T>() -> string;\n"
                     "external check(ok: bool);\n"
                     "check(typeName<[int]>() == \"[int]\");\n")
          && !vm.type_arg(0) && !vm.type_arg_name(0),
        "type arguments are known");

  jz::value text;
  check(vm.bind("keep", [&text](jz::value any) { text = std::move(any); })
          && vm.exec("external keep(text: string); keep(\"a\" + \"b\");"),
        "a value is kept");
  jz::value copy = text;
  text = jz::value();
  check(copy.as<std::string>() == "ab" && text.is_null(),
        "the copy stays the same");
}

static void
check_structs(jz::vm& vm)
{
  const std::string declarations =
    "struct Vec2 { x: float, y: float }\n"
    "struct Player {\n"
    "  name: string,\n"
    "  position: Vec2,\n"
    "  scores: [int],\n"
    "  target: ?string,\n"
    "  alive: bool,\n"
    "}\n"
    "struct Player impl { external moved(by: Vec2) -> Player; }\n"
    "external spawn(name: string) -> Player;\n"
    "external check(ok: bool);\n";
  check(vm.bind("spawn",
                [](std::string name) {
                  return player{std::move(name), {1, 2}, {7, 8}, {}, true};
                })
          && vm.bind("Player.moved",
                     [](player self, const vec2& by) {
                       self.position.x += by.x;
                       self.position.y += by.y;
                       return self;
                     }),
        "struct functions are bound");
  check(vm.exec(declarations
                + "let ada = spawn(\"Ada\");\n"
                  "let moved = ada.moved(Vec2 { x: 1.0, y: 1.0 });\n"
                  "check(moved.position == Vec2 { x: 2.0, y: 3.0 });\n"
                  "check(ada.position.x == 1.0);\n"
                  "check(moved.scores == [7, 8]);\n"
                  "check(moved.name == \"Ada\");\n"
                  "check(moved.target == null);\n"),
        "structs are converted");

  check(vm.bind("old", [] { return outdated{1, 2}; }), "a struct is bound");
  check(!vm.exec("struct Old { hp: int } external old() -> Old; old();"),
        "missing fields are reported");
  check(!vm.exec("external old() -> int; old();"),
        "missing structs are reported");
}

static void
check_enums(jz::vm& vm)
{
  const std::string declarations =
    "enum State { Idle, Running, Paused }\n"
    "enum Event { Hit(amount: int, at: Vec2), Say(text: string), Died, New }\n"
    "struct Vec2 { x: float, y: float }\n"
    "external toggle(state: State) -> State;\n"
    "external broken(kind: int) -> State;\n"
    "external echo(event: Event) -> Event;\n"
    "external history() -> [Event];\n"
    "external last(events: [Event]) -> ?Event;\n"
    "external old(event: Event) -> Event;\n"
    "external makeOld() -> Event;\n"
    "external name<T>(value: T) -> string;\n"
    "external check(ok: bool);\n";
  check(vm.bind("toggle",
                [](state now) {
                  return now == state::idle ? state::running : state::idle;
                })
          && vm.bind("broken",
                     [](int32_t kind) {
                       return kind == 0 ? state::unknown : state::unlisted;
                     })
          && vm.bind("echo",
                     [](event any) {
                       if (hit* found = std::get_if<hit>(&any)) {
                         found->amount *= 2;
                         found->at.x += 1;
                       }
                       return any;
                     })
          && vm.bind("history",
                     [] {
                       return std::vector<event>{hit{1, {2, 3}}, say{"hi"},
                                                 died{}};
                     })
          && vm.bind("last",
                     [](const std::vector<event>& all) {
                       return all.empty() ? std::nullopt
                                          : std::optional(all.back());
                     })
          && vm.bind("old", [](old_event any) { return any; })
          && vm.bind("makeOld", [] { return old_event(old_hit{1}); })
          && vm.bind("name",
                     [](const jz::value& any) {
                       auto member = any.member("Event");
                       if (!member) {
                         return std::string("none");
                       }
                       switch (*member) {
                         case jz::id("Say"):
                           return "Say " + *any.field<std::string>("text");
                         default:
                           return std::string(*any.member_name());
                       }
                     }),
        "enum functions are bound");
  check(vm.exec(declarations
                + "check(toggle(State.Idle) == State.Running);\n"
                  "check(toggle(State.Running) == State.Idle);\n"
                  "let at = Vec2 { x: 1.0, y: 1.0 };\n"
                  "let hit = Event.Hit(5, at);\n"
                  "check(echo(hit) == Event.Hit(10, Vec2 { ..at, x: 2.0 }));\n"
                  "check(hit == Event.Hit(5, at));\n"
                  "check(echo(Event.Say(\"a\")) == Event.Say(\"a\"));\n"
                  "check(echo(Event.Died) == Event.Died);\n"
                  "let total = 0;\n"
                  "for event in history() {\n"
                  "  match event {\n"
                  "    Hit(amount, at) => { total += amount + cast<int>(at.y); },\n"
                  "    Say(text) => { check(text == \"hi\"); total += 10; },\n"
                  "    Died => { total += 100; },\n"
                  "    New => { check(false); },\n"
                  "  }\n"
                  "}\n"
                  "check(total == 114);\n"
                  "check(last(history()) == Event.Died);\n"
                  "check(last([]) == null);\n"
                  "check(name(Event.Say(\"b\")) == \"Say b\");\n"
                  "check(name(Event.Died) == \"Died\");\n"
                  "check(name(State.Idle) == \"none\");\n"),
        "enums are converted");

  check(!vm.exec(declarations + "toggle(State.Paused);"),
        "members that the host doesn't know are rejected");
  check(!vm.exec(declarations + "echo(Event.New);"),
        "the same for members of a variant");
  check(!vm.exec(declarations + "broken(0);"), "missing members are reported");
  check(!vm.exec(declarations + "broken(1);"), "unlisted values are reported");
  check(!vm.exec(declarations + "old(Event.Hit(1, Vec2 { x: 1.0, y: 1.0 }));"),
        "missing values are rejected");
  check(!vm.exec(declarations + "makeOld();"), "missing values are reported");
}

static void
check_handles(jz::vm& vm)
{
  sound jump;
  const std::string declarations =
    "external struct Texture;\n"
    "external struct Sound;\n"
    "struct Texture impl {\n"
    "  external path() -> string;\n"
    "  external width() -> int;\n"
    "  external resize(width: int);\n"
    "}\n"
    "struct Sound impl { external play(); }\n"
    "external load(path: string) -> ?Texture;\n"
    "external loadAll(paths: [string]) -> [Texture];\n"
    "external jump() -> Sound;\n"
    "external isNull(texture: ?Texture) -> bool;\n"
    "external check(ok: bool);\n";
  check(vm.bind("load",
                [](std::string path) -> std::unique_ptr<texture> {
                  return path.empty() ? nullptr
                                      : std::make_unique<texture>(path);
                })
          && vm.bind("loadAll",
                     [](const std::vector<std::string>& paths) {
                       std::vector<std::unique_ptr<texture>> all;
                       for (const std::string& path : paths) {
                         all.push_back(std::make_unique<texture>(path));
                       }
                       return all;
                     })
          && vm.bind("Texture.path", &texture::path)
          && vm.bind("Texture.width", &texture::width)
          && vm.bind("Texture.resize", &texture::resize)
          && vm.bind("jump", [&jump] { return &jump; })
          && vm.bind("Sound.play", [](sound& self) { ++self.plays; })
          && vm.bind("isNull", [](const texture* image) { return !image; }),
        "handle functions are bound");
  check(vm.exec(declarations
                + "let images = loadAll([\"a.png\", \"b.png\"]);\n"
                  "check(images[1].path() == \"b.png\");\n"
                  "images[1].resize(32);\n"
                  "check(images[1].width() == 32);\n"
                  "check(images[0].width() == 64);\n"
                  "check(isNull(load(\"\")));\n"
                  "check(!isNull(load(\"c.png\")));\n"
                  "jump().play();\n"),
        "handles are used");
  check(texture::live == 0, "the script deletes its handles");
  check(jump.plays == 1, "the host keeps its own");
  check(!vm.exec("external load(path: string) -> int; load(\"a.png\");"),
        "missing handles are reported");
  check(texture::live == 0, "failed handles are deleted");
}

static void
check_loader(jz::vm& vm)
{
  std::string library;
  int calls = 0;
  auto load = [&](std::string_view path) -> std::optional<std::string> {
    ++calls;
    return path == "json.jz" || path == "syntax.jz" || path == "files.jz"
           ? std::optional(library)
           : std::nullopt;
  };
  check(vm.set_loader(load), "a loader is set");

  library = "package json; export hello() -> string { return \"hello\"; }";
  check(vm.exec("import json; external check(ok: bool);\n"
                "check(json.hello() == \"hello\");")
          && calls == 1,
        "the library can be replaced");
  check(!vm.exec("import other;"), "missing files are reported");

  library = "export hello() {}";
  check(!vm.exec("import json;"), "the library needs its package");

  library = "package json;\n"
            "export external encode() -> string;\n"
            "export external pretty(value: int, indent: int) -> string;\n";
  for (const char* call : {"json.encode()", "json.pretty(1, 2)"}) {
    check(!vm.exec("import json; " + std::string(call) + ";"),
          "wrong declarations are reported");
  }

  library = "package syntax;\n"
            "export struct Token { kind: int }\n"
            "export enum Node { Token(token: Token), Rule }\n"
            "export enum ParseResult { Ok(root: Node) }\n"
            "export external parse(source: string) -> ParseResult;\n"
            "export external tokenize() -> int;\n";
  for (const char* call : {"parse(\"\")", "parse(\"let\")", "tokenize()"}) {
    check(!vm.exec("import syntax; " + std::string(call) + ";"),
          "wrong declarations of the syntax are reported");
  }

  library = "package files;\n"
            "export enum ReadResult { Ok, Failed }\n"
            "export external read(path: string) -> ReadResult;\n"
            "export external write(path: string) -> int;\n"
            "export external exists() -> bool;\n"
            "export external remove(path: string) -> int;\n"
            "export external list(path: string) -> int;\n"
            "export external createDirectory() -> int;\n";
  for (const char* call : {"read(\"json.jz\")", "read(\"missing\")",
                           "write(\"\")", "exists()", "remove(\"\")", "list(\".\")",
                           "list(\"missing\")", "createDirectory()"}) {
    check(!vm.exec("import files; " + std::string(call) + ";"),
          "wrong declarations of the files are reported");
  }

  check(vm.set_loader([](std::string_view) {
    return std::string("package game; export let one = 1;");
  }) && vm.exec("import game; let two = one + one;"),
        "a loader can be replaced");
}

static void
check_builtins(jz::vm& vm)
{
  std::string printed;
  check(vm.bind("print",
                [&](const jz::value& value) {
                  printed += value.as<std::string>().value_or("?");
                })
          && vm.exec("print(\"a\"); print(1);") && printed == "a?",
        "the host can replace print");

  int calls = 0;
  check(vm.bind("find", [&] { ++calls; })
          && vm.exec("external check(ok: bool);\n"
                     "check(find([1, 2], (n: int) => n > 1) == 2);")
          && calls == 0,
        "the host can't replace other builtins by accident");

  check(vm.bind("isBig", [](int32_t n) { return n > 1; })
          && vm.exec("external check(ok: bool);\n"
                     "external isBig(n: int) -> bool;\n"
                     "check(filter([1, 2, 3], isBig) == [2, 3]);"),
        "builtins can call the host");
  check(vm.bind("fail", [](std::string) -> jz::result<bool> {
          return jz::error("No");
        })
          && !vm.exec("external fail(text: string) -> bool;\n"
                      "any([\"a\" + \"b\"], (text: string) => fail(text));")
          && !vm.exec("external fail(text: string) -> bool;\n"
                      "any([\"a\" + \"b\"], fail);")
          && vm.exec("external check(ok: bool);\n"
                     "check(all([1], (n: int) => n == 1));"),
        "errors of the host pass through builtins");
}

static void
check_machines(jz::vm vm)
{
  check(vm.exec("external add(a: int, b: int) -> int; add(1, 2);"),
        "a moved machine keeps its functions");

  bool bound = true;
  check(vm.bind("bind", [&] { bound = vm.bind("late", [] {}); })
          && vm.exec("external bind(); bind();") && !bound,
        "functions can't be bound while a script runs");

  jz::vm other = std::move(vm);
  check(!vm && !vm.exec("") && !vm.bind("add", add), "a moved machine is empty");
  check(other.exec("import game; let two = game.one + 1;"),
        "a moved machine keeps its loader");
  check(!vm.set_loader([](std::string_view) { return std::nullopt; }),
        "an empty machine has no loader");
}

int
main()
{
  jz::library library;
  if (!library) {
    return 1;
  }

  jz::vm vm;
  if (!vm) {
    return 1;
  }

  check_functions(vm);
  check_values(vm);
  check_structs(vm);
  check_enums(vm);
  check_handles(vm);
  check_loader(vm);
  check_builtins(vm);
  check_machines(std::move(vm));
  return failures != 0;
}
