#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include "jz.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using namespace std::string_literals;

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
};

class texture
{
public:
  explicit texture(std::string path) : path_(std::move(path)) { ++live; }

  ~texture() { --live; }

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

struct died
{};

using event = std::variant<died, hit>;

/* Has another field than the `Hit` of the script */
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
  jz::field("scores", &player::scores), jz::field("target", &player::target));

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
  "Event", jz::member<died>("Died"),
  jz::member<hit>("Hit", jz::field("amount", &hit::amount),
                  jz::field("at", &hit::at)));

template <>
inline constexpr auto jz::type_of<old_event> = jz::as_enum(
  "Event", jz::member<old_hit>("Hit", jz::field("damage", &old_hit::damage)));

static_assert(jz::readable<std::vector<std::optional<event>>>);
static_assert(!jz::readable<std::variant<int32_t>>);
static_assert(jz::readable<const texture*> && !jz::writable<const texture*>);
static_assert(!jz::readable<texture> && !jz::readable<std::unique_ptr<texture>>);
static_assert(!jz::readable<char>);
static_assert(jz::id("Hit") == std::string_view("Hits").substr(0, 3));

struct machine
{
  jz::vm vm;

  /* Runs a script that can use `expect` */
  bool
  exec(const std::string& script)
  {
    auto expect = [](bool ok) -> jz::result<void> {
      if (!ok) {
        return jz::error("The expectation failed");
      }
      return {};
    };
    return vm.bind("expect", expect)
        && vm.exec("external expect(ok: bool);" + script);
  }
};

static int32_t
add(int32_t a, int32_t b)
{
  return a + b;
}

TEST_CASE_FIXTURE(machine, "functions, lambdas and mutable lambdas are bound")
{
  int32_t score = 0;
  CHECK(vm.bind("add", add));
  CHECK(vm.bind("addScore", [&](int32_t points) { return score += points; }));
  CHECK(vm.bind("count", [n = 0]() mutable noexcept { return ++n; }));

  CHECK(exec(R"(
    external add(a: int, b: int) -> int;
    external addScore(points: int) -> int;
    external count() -> int;
    expect(add(b: 1, a: 2) == 3);
    expect(addScore(10) == 10);
    count();
    expect(count() == 2);
  )"));
  CHECK(score == 10);
}

TEST_CASE_FIXTURE(machine, "a wrong declaration is reported")
{
  vm.bind("add", add);
  CHECK_FALSE(exec("external add(a: int) -> int; add(1);"));
  CHECK_FALSE(exec("external add(a: int, b: float) -> int; add(1, 1.0);"));
  CHECK_FALSE(exec("external add(a: int, b: int) -> string; add(1, 1);"));
}

TEST_CASE_FIXTURE(machine, "a function can fail")
{
  vm.bind("half", [](int32_t n) -> jz::result<int32_t> {
    if (n % 2 != 0) {
      return jz::error(std::to_string(n) + " is odd");
    }
    return n / 2;
  });
  const std::string half = "external half(n: int) -> int;";
  CHECK(exec(half + "expect(half(4) == 2);"));
  CHECK_FALSE(exec(half + "half(3);"));

  /* Also inside of a builtin, which has to clean up */
  CHECK(exec(half + "expect(map([2, 4], half) == [1, 2]);"));
  CHECK_FALSE(exec(half + "map([2, 3], half);"));
  CHECK_FALSE(exec(half + "any([2, 3], (n: int) => half(n) == 0);"));
  CHECK_FALSE(exec(half + R"(map(["a" + "b"], (text: string) => half(length(text) + 1));)"));
}

TEST_CASE_FIXTURE(machine, "the machine owns the function until it is replaced")
{
  auto counter = std::make_shared<int>(0);
  CHECK(vm.bind("log", [counter](const std::string&) { ++*counter; }));
  CHECK(counter.use_count() == 2);
  CHECK(exec(R"(external log(text: string); log("a");)"));
  CHECK(*counter == 1);

  CHECK(vm.bind("log", [](std::string&&) {}));
  CHECK(counter.use_count() == 1);
}

TEST_CASE_FIXTURE(machine, "simple types are converted")
{
  vm.bind("small", [](uint8_t number) { return number; });
  vm.bind("big", [] { return int64_t(1) << 40; });
  vm.bind("half", [](double number) { return number / 2; });
  vm.bind("literal", [] { return "text"; });
  vm.bind("empty", [] { return std::string_view(); });

  CHECK(exec(R"(
    external small(number: int) -> int;
    external half(number: float) -> float;
    external literal() -> string;
    external empty() -> string;
    expect(small(255) == 255);
    expect(half(3.0) == 1.5);
    expect(literal() == "text");
    expect(empty() == "");
  )"));

  /* Numbers that don't fit are errors */
  CHECK_FALSE(exec("external small(number: int) -> int; small(256);"));
  CHECK_FALSE(exec("external big() -> int; big();"));
}

TEST_CASE_FIXTURE(machine, "optionals and vectors are converted")
{
  vm.bind("next", [](std::optional<int32_t> n) {
    return n ? std::optional(*n + 1) : std::nullopt;
  });
  vm.bind("invert", [](std::vector<bool> flags) {
    flags.flip();
    return flags;
  });
  vm.bind("same", [](const std::vector<std::vector<std::string>>& rows) { return rows; });

  CHECK(exec(R"(
    external next(n: ?int) -> ?int;
    external invert(flags: [bool]) -> [bool];
    external same(rows: [[string]]) -> [[string]];
    expect(next(1) == 2);
    expect(next(null) == null);
    expect(invert([true, false]) == [false, true]);
    expect(same([["a"], []]) == [["a"], []]);
  )"));
}

TEST_CASE_FIXTURE(machine, "a value can have any type")
{
  jz::value value;
  vm.bind("set", [&](jz::value any) { value = std::move(any); });
  const std::string set = "external set<T>(value: T);";

  CHECK(exec(set + "set(null);"));
  CHECK(value.is_null());

  CHECK(exec(set + "set(1);"));
  CHECK(value.as<int32_t>() == 1);
  CHECK_FALSE(value.as<std::string>());
  CHECK_FALSE(value.as<bool>());
  CHECK_FALSE(value.size());

  CHECK(exec(set + "set([1, 2]);"));
  CHECK(value.size() == 2);
  CHECK(value.item<int32_t>(1) == 2);
  CHECK_FALSE(value.item(2));

  CHECK(exec(set + R"(set("a" + "b");)"));
  jz::value copy = value;
  value = jz::value();
  CHECK(copy.as<std::string>() == "ab");
  CHECK(value.is_null());
}

TEST_CASE_FIXTURE(machine, "a function knows its type arguments")
{
  vm.bind("typeName", [&] { return std::string(vm.type_arg_name(0).value_or("")); });
  vm.bind("isInt", [&] { return vm.type_arg(0) == "int" && !vm.type_arg(1); });
  vm.bind("Player.typeName", [&](const jz::value&) {
    return std::string(vm.type_arg_name(0).value_or(""));
  });

  CHECK(exec(R"(
    struct Player { hp: int = 100 }
    struct Player impl { external typeName<T>() -> string; }
    external typeName<T>() -> string;
    external isInt<T>() -> bool;
    arrayName<T>(value: T) -> string { return typeName<[T]>(); }
    expect(typeName<[?Player]>() == "[?Player]");
    expect(Player {}.typeName<float>() == "float");
    expect(arrayName(true) == "[bool]");
    expect(isInt<int>());
  )"));
  CHECK_FALSE(vm.type_arg(0));
  CHECK_FALSE(vm.type_arg_name(0));
}

TEST_CASE_FIXTURE(machine, "structs are converted")
{
  vm.bind("spawn", [](std::string name) {
    return player{std::move(name), {1, 2}, {7, 8}, {}};
  });
  vm.bind("Player.moved", [](player self, const vec2& by) {
    self.position.x += by.x;
    self.position.y += by.y;
    return self;
  });

  CHECK(exec(R"(
    struct Vec2 { x: float, y: float }
    struct Player { name: string, position: Vec2, scores: [int], target: ?string }
    struct Player impl { external moved(by: Vec2) -> Player; }
    external spawn(name: string) -> Player;
    let ada = spawn("Ada");
    let by = Vec2 { x: 1.0, y: 1.0 };
    expect(ada.moved(by) == Player {
      name: "Ada", position: Vec2 { x: 2.0, y: 3.0 }, scores: [7, 8], target: null
    });
    expect(ada.position.x == 1.0);
  )"));
}

TEST_CASE_FIXTURE(machine, "a script needs the structs of the host")
{
  vm.bind("origin", [] { return vec2{0, 0}; });
  CHECK_FALSE(exec("external origin() -> int; origin();"));
  CHECK_FALSE(exec("struct Vec2 { x: float } external origin() -> Vec2; origin();"));
}

TEST_CASE_FIXTURE(machine, "enums are converted")
{
  vm.bind("toggle", [](state now) {
    return now == state::idle ? state::running : state::idle;
  });
  vm.bind("broken", [](bool listed) { return listed ? state::unknown : state::unlisted; });

  const std::string script = R"(
    enum State { Idle, Running, Paused }
    external toggle(state: State) -> State;
    external broken(listed: bool) -> State;
  )";
  CHECK(exec(script + R"(
    expect(toggle(State.Idle) == State.Running);
    expect(toggle(State.Running) == State.Idle);
  )"));
  CHECK_FALSE(exec(script + "toggle(State.Paused);"));
  CHECK_FALSE(exec(script + "broken(true);"));
  CHECK_FALSE(exec(script + "broken(false);"));
}

TEST_CASE_FIXTURE(machine, "enums with values are variants")
{
  vm.bind("twice", [](event any) {
    if (hit* found = std::get_if<hit>(&any)) {
      found->amount *= 2;
    }
    return any;
  });
  vm.bind("history", [] { return std::vector<event>{hit{1, {2, 3}}, died{}}; });
  vm.bind("readOld", [](old_event) {});
  vm.bind("makeOld", [] { return old_event(old_hit{1}); });

  const std::string script = R"(
    struct Vec2 { x: float, y: float }
    enum Event { Hit(amount: int, at: Vec2), Died, New }
    external twice(event: Event) -> Event;
    external history() -> [Event];
    external readOld(event: Event);
    external makeOld() -> Event;
    let hit = Event.Hit(1, Vec2 { x: 2.0, y: 3.0 });
  )";
  CHECK(exec(script + R"(
    expect(twice(hit) == Event.Hit(2, Vec2 { x: 2.0, y: 3.0 }));
    expect(twice(Event.Died) == Event.Died);
    expect(history() == [hit, Event.Died]);
  )"));
  CHECK_FALSE(exec(script + "twice(Event.New);"));
  CHECK_FALSE(exec(script + "readOld(hit);"));
  CHECK_FALSE(exec(script + "makeOld();"));
}

TEST_CASE_FIXTURE(machine, "members are compared by id")
{
  vm.bind("describe", [](const jz::value& any) -> std::string {
    auto member = any.member("Event");
    if (!member) {
      return "another type";
    }
    switch (*member) {
      case jz::id("Say"):
        return "Say " + any.field<std::string>("text").value_or("nothing");
      default:
        return std::string(any.member_name().value_or("no name"));
    }
  });

  CHECK(exec(R"(
    enum Event { Say(text: string), Died }
    enum State { Idle }
    external describe<T>(value: T) -> string;
    expect(describe(Event.Say("hi")) == "Say hi");
    expect(describe(Event.Died) == "Died");
    expect(describe(State.Idle) == "another type");
  )"));
}

TEST_CASE_FIXTURE(machine, "a script owns the handles that it gets as unique_ptr")
{
  vm.bind("load", [](std::string path) {
    return path.empty() ? nullptr : std::make_unique<texture>(path);
  });
  vm.bind("Texture.path", &texture::path);
  vm.bind("Texture.width", &texture::width);
  vm.bind("Texture.resize", &texture::resize);
  vm.bind("isNull", [](const texture* image) { return !image; });

  CHECK(exec(R"(
    external struct Texture;
    struct Texture impl {
      external path() -> string;
      external width() -> int;
      external resize(width: int);
    }
    external load(path: string) -> ?Texture;
    external isNull(texture: ?Texture) -> bool;
    let image = load("a.png");
    expect(isNull(load("")) && !isNull(image));
    if image != null {
      image.resize(32);
      expect(image.width() == 32);
      expect(image.path() == "a.png");
    }
  )"));
  CHECK(texture::live == 0);

  /* Nothing leaks when the script can't take it */
  CHECK_FALSE(exec(R"(external load(path: string) -> int; load("a.png");)"));
  CHECK(texture::live == 0);
}

TEST_CASE_FIXTURE(machine, "the host keeps the handles that it gives as pointers")
{
  sound jump;
  vm.bind("jump", [&] { return &jump; });
  vm.bind("Sound.play", [](sound& self) { ++self.plays; });
  CHECK(exec(R"(
    external struct Sound;
    struct Sound impl { external play(); }
    external jump() -> Sound;
    jump().play();
  )"));
  CHECK(jump.plays == 1);
}

TEST_CASE_FIXTURE(machine, "a loader can replace the library")
{
  std::string library = R"(package json; export hello() -> string { return "hello"; })";
  CHECK(vm.set_loader([&](std::string_view path) {
    return path == "json.jz" ? std::optional(library) : std::nullopt;
  }));

  CHECK(exec(R"(import json; expect(json.hello() == "hello");)"));
  CHECK_FALSE(exec("import other;"));
  library = "export hello() {}";
  CHECK_FALSE(exec("import json;")); /* It needs `package json;` */
}

/* The functions in C must not trust the declarations of another library */
TEST_CASE_FIXTURE(machine, "a library with wrong declarations is reported")
{
  std::string library;
  vm.set_loader([&](std::string_view) { return std::optional(library); });

  library = R"(
    package json;
    export external encode() -> string;
    export external pretty(value: int, indent: int) -> string;
  )";
  for (const char* call : {"encode()", "pretty(1, 2)"}) {
    CAPTURE(call);
    CHECK_FALSE(vm.exec("import json; json."s + call + ";"));
  }

  library = R"(
    package syntax;
    export struct Token { kind: int }
    export enum Node { Token(token: Token), Rule }
    export enum ParseResult { Ok(root: Node) }
    export external parse(source: string) -> ParseResult;
    export external tokenize() -> int;
  )";
  for (const char* call : {R"(parse(""))", R"(parse("let"))", "tokenize()"}) {
    CAPTURE(call);
    CHECK_FALSE(vm.exec("import syntax; syntax."s + call + ";"));
  }

  library = R"(
    package files;
    export enum ReadResult { Ok, Failed }
    export external read(path: string) -> ReadResult;
    export external write(path: string) -> int;
    export external exists() -> bool;
    export external remove(path: string) -> int;
    export external list(path: string) -> int;
    export external createDirectory() -> int;
  )";
  for (const char* call : {R"(read("json.jz"))", R"(read("missing"))", R"(write(""))",
                           "exists()", R"(remove(""))", R"(list("."))", R"(list("missing"))",
                           "createDirectory()"}) {
    CAPTURE(call);
    CHECK_FALSE(vm.exec("import files; files."s + call + ";"));
  }
}

TEST_CASE_FIXTURE(machine, "only `print` and `println` can be replaced")
{
  std::string printed;
  vm.bind("print", [&](std::string_view text) { printed += text; });
  CHECK(exec(R"(print("a"); print("é");)"));
  CHECK(printed == "aé");

  vm.bind("find", [] { return 0; });
  CHECK(exec("expect(find([1, 2], (n: int) => n > 1) == 2);"));
}

TEST_CASE_FIXTURE(machine, "nothing can be bound while a script runs")
{
  bool bound = true;
  vm.bind("bind", [&] { bound = vm.bind("late", [] {}); });
  CHECK(exec("external bind(); bind();"));
  CHECK_FALSE(bound);
}

TEST_CASE("a machine can be moved")
{
  jz::vm old;
  old.bind("add", add);
  old.set_loader([](std::string_view) { return "package game; export let one = 1;"s; });

  jz::vm vm = std::move(old);
  CHECK(vm.exec("import game; external add(a: int, b: int) -> int; add(game.one, 2);"));

  CHECK_FALSE(old);
  CHECK_FALSE(old.exec(""));
  CHECK_FALSE(old.bind("add", add));
  CHECK_FALSE(old.set_loader([](std::string_view) { return std::nullopt; }));
}

int
main(int argc, char** argv)
{
  jz::library library;
  return library ? doctest::Context(argc, argv).run() : 1;
}
