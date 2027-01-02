#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "jz.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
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

/* Can contain itself, which is `?Node` in a script */
struct node
{
  int32_t number;
  std::shared_ptr<node> next;
};

/* Can't be copied, so a reference to it must be enough */
struct track
{
  explicit track(std::string track_title) : title(std::move(track_title)) {}

  track(track&&) = default;

  std::string title;
};

struct celsius
{
  float degrees;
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
inline constexpr auto jz::type_of<node> = jz::as_struct(
  "Node", jz::field("number", &node::number), jz::field("next", &node::next));

template <>
inline constexpr auto jz::type_of<track> =
  jz::as_struct("Track", jz::field("title", &track::title));

template <>
struct jz::converter<celsius>
{
  static constexpr const char* type = "float";

  static bool
  load(jz_script*, jz_value from, celsius& out) { return jz_get_float(from, &out.degrees); }

  static bool
  save(jz_script*, const celsius& from, jz_value* out)
  {
    *out = jz_float(from.degrees);
    return true;
  }
};

template <>
inline constexpr auto jz::type_of<texture> = jz::as_handle("Texture");

template <>
inline constexpr auto jz::type_of<sound> = jz::as_handle("Sound");

template <>
inline constexpr auto jz::type_of<state> = jz::as_enum(
  "State", jz::member("Idle", state::idle),
  jz::member("Running", state::running), jz::member("Unknown", state::unknown));

/* The values don't have to start at zero, or fit into an int of a script */
struct door
{
  enum class side : uint8_t
  {
    left = 200,
    right = 7,
  };

  side hinge = side::left;
  std::vector<side> locks;
  std::optional<side> handle;
};

enum class planet : uint64_t
{
  earth = UINT64_MAX,
  mars = 1,
};

enum old_style
{
  old_first,
  old_second,
};

template <>
inline constexpr auto jz::type_of<door::side> =
  jz::as_enum("Side", jz::member("Left", door::side::left),
              jz::member("Right", door::side::right));

template <>
inline constexpr auto jz::type_of<door> = jz::as_struct(
  "Door", jz::field("hinge", &door::hinge), jz::field("locks", &door::locks),
  jz::field("handle", &door::handle));

template <>
inline constexpr auto jz::type_of<planet> = jz::as_enum(
  "Planet", jz::member("Earth", planet::earth), jz::member("Mars", planet::mars));

template <>
inline constexpr auto jz::type_of<old_style> = jz::as_enum(
  "Old", jz::member("First", old_first), jz::member("Second", old_second));

template <>
inline constexpr auto jz::type_of<event> = jz::as_enum(
  "Event", jz::member<died>("Died"),
  jz::member<hit>("Hit", jz::field("amount", &hit::amount),
                  jz::field("at", &hit::at)));

template <>
inline constexpr auto jz::type_of<old_event> = jz::as_enum(
  "Event", jz::member<old_hit>("Hit", jz::field("damage", &old_hit::damage)));

template <typename T>
struct found
{
  T value;
};

template <typename T>
using option = std::variant<died, found<T>>;

template <typename T>
inline constexpr auto jz::type_of<option<T>> = jz::as_enum(
  "Option", jz::member<died>("None"),
  jz::member<found<T>>("Some", jz::field("value", &found<T>::value)));

static_assert(jz::readable<std::vector<std::optional<event>>>);
static_assert(!jz::readable<std::variant<int32_t>>);
static_assert(jz::readable<const texture*> && !jz::writable<const texture*>);
static_assert(!jz::readable<texture> && !jz::readable<std::unique_ptr<texture>>);
static_assert(jz::readable<std::shared_ptr<const texture>>
              && !jz::writable<std::shared_ptr<const texture>>);
static_assert(jz::writable<std::shared_ptr<const vec2>>);
static_assert(jz::writable<std::vector<std::unique_ptr<texture>>>
              && !jz::writable<const std::vector<std::unique_ptr<texture>>&>);
static_assert(jz::writable<const std::vector<track>&> && !jz::readable<track>);
static_assert(!jz::readable<std::shared_ptr<int32_t>>);
static_assert(jz::readable<std::unordered_map<state, std::vector<vec2>>>);
static_assert(!jz::readable<char>);
static_assert(jz::id("Hit") == std::string_view("Hits").substr(0, 3));

static bool
run(jz::vm& vm, const std::string& text)
{
  return vm.load("test.jz", text).run();
}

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
        && run(vm, script + "external expect(ok: bool);");
  }
};

static int32_t
add(int32_t a, int32_t b)
{
  return a + b;
}

TEST_CASE_FIXTURE(machine, "a function is bound")
{
  CHECK(vm.bind("add", add));
  CHECK(exec("external add(a: int, b: int) -> int; expect(add(b: 1, a: 2) == 3);"));
}

TEST_CASE_FIXTURE(machine, "a lambda is bound with what it captures")
{
  int32_t score = 0;
  CHECK(vm.bind("addScore", [&](int32_t points) { return score += points; }));
  CHECK(exec("external addScore(points: int) -> int; expect(addScore(10) == 10);"));
  CHECK(score == 10);
}

TEST_CASE_FIXTURE(machine, "a mutable lambda keeps its state")
{
  CHECK(vm.bind("count", [n = 0]() mutable noexcept { return ++n; }));
  CHECK(exec("external count() -> int; count(); expect(count() == 2);"));
}

TEST_CASE_FIXTURE(machine, "a wrong declaration is reported")
{
  vm.bind("add", add);
  CHECK_FALSE(exec("external add(a: int) -> int; add(1);"));
  CHECK_FALSE(exec("external add(a: int, b: float) -> int; add(1, 1.0);"));
  CHECK_FALSE(exec("external add(a: int, b: int) -> string; add(1, 1);"));
}

struct half_machine : machine
{
  half_machine()
  {
    vm.bind("half", [](int32_t n) -> jz::result<int32_t> {
      if (n % 2 != 0) {
        return jz::error(std::to_string(n) + " is odd");
      }
      return n / 2;
    });
  }

  bool
  half(const std::string& script) { return exec("external half(n: int) -> int;" + script); }
};

TEST_CASE_FIXTURE(half_machine, "a function can fail")
{
  CHECK(half("expect(half(4) == 2);"));
  CHECK_FALSE(half("half(3);"));
}

TEST_CASE_FIXTURE(half_machine, "a function can fail inside of a builtin")
{
  CHECK(half("expect([2, 4].map(half) == [1, 2]);"));
  CHECK_FALSE(half("[2, 3].map(half);"));
  CHECK_FALSE(half("[2, 3].any((n: int) => half(n) == 0);"));
  CHECK_FALSE(half(R"(["a" + "b"].map((text: string) => half(text.length() + 1));)"));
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

TEST_CASE_FIXTURE(machine, "functions with the same id are both kept")
{
  static_assert(jz::id("nhl4frcjz6gl7f") == jz::id("n7534wrcpiesha"));
  auto first = std::make_shared<int32_t>(1);
  auto second = std::make_shared<int32_t>(2);
  vm.bind("nhl4frcjz6gl7f", [first] { return *first; });
  vm.bind("n7534wrcpiesha", [second] { return *second; });
  CHECK(first.use_count() == 2);
  CHECK(second.use_count() == 2);
  CHECK(exec("external nhl4frcjz6gl7f() -> int; expect(nhl4frcjz6gl7f() == 1);"));
  CHECK(exec("external n7534wrcpiesha() -> int; expect(n7534wrcpiesha() == 2);"));
}

TEST_CASE_FIXTURE(machine, "numbers of any size are converted")
{
  vm.bind("small", [](uint8_t number) { return number; });
  vm.bind("half", [](double number) { return number / 2; });
  CHECK(exec("external small(number: int) -> int; expect(small(255) == 255);"));
  CHECK(exec("external half(number: float) -> float; expect(half(3.0) == 1.5);"));
}

TEST_CASE_FIXTURE(machine, "a number that doesn't fit is an error")
{
  vm.bind("small", [](uint8_t number) { return number; });
  vm.bind("big", [] { return int64_t(1) << 40; });
  CHECK_FALSE(exec("external small(number: int) -> int; small(256);"));
  CHECK_FALSE(exec("external big() -> int; big();"));
}

TEST_CASE_FIXTURE(machine, "every kind of text is converted")
{
  vm.bind("literal", [] { return "text"; });
  vm.bind("empty", [] { return std::string_view(); });
  CHECK(exec(R"(external literal() -> string; expect(literal() == "text");)"));
  CHECK(exec(R"(external empty() -> string; expect(empty() == "");)"));
}

TEST_CASE_FIXTURE(machine, "optionals are converted")
{
  vm.bind("next", [](std::optional<int32_t> n) {
    return n ? std::optional(*n + 1) : std::nullopt;
  });
  CHECK(exec("external next(n: ?int) -> ?int; expect(next(1) == 2); expect(next(null) == null);"));
}

TEST_CASE_FIXTURE(machine, "a vector of bools is converted")
{
  vm.bind("invert", [](std::vector<bool> flags) {
    flags.flip();
    return flags;
  });
  CHECK(exec(R"(
    external invert(flags: [bool]) -> [bool];
    expect(invert([true, false]) == [false, true]);
  )"));
}

TEST_CASE_FIXTURE(machine, "a vector of vectors is converted")
{
  vm.bind("same", [](const std::vector<std::vector<std::string>>& rows) { return rows; });
  CHECK(exec(R"(
    external same(rows: [[string]]) -> [[string]];
    expect(same([["a"], []]) == [["a"], []]);
  )"));
}

using ages = std::unordered_map<std::string, int32_t>;

TEST_CASE_FIXTURE(machine, "a dictionary is converted, and the script keeps its own")
{
  ages seen;
  vm.bind("older", [&](const ages& people) {
    seen = people;
    ages result = people;
    for (auto& [name, age] : result) {
      ++age;
    }
    return result;
  });
  CHECK(exec(R"(
    external older(people: [string: int]) -> [string: int];
    let people = ["Ada": 36, "Bob": 20];
    expect(older(people) == ["Bob": 21, "Ada": 37]);
    expect(people == ["Ada": 36, "Bob": 20]);
  )"));
  CHECK(seen == ages{{"Ada", 36}, {"Bob", 20}});
}

TEST_CASE_FIXTURE(machine, "an empty dictionary is converted")
{
  vm.bind("same", [](ages people) { return people; });
  CHECK(exec("external same(people: [string: int]) -> [string: int]; expect(same([:]) == [:]);"));
}

TEST_CASE_FIXTURE(machine, "the values of a dictionary can have any type")
{
  vm.bind("count", [](std::unordered_map<std::string_view, jz::value> any) {
    return any.size();
  });
  CHECK(exec(R"(
    external count<T>(items: [string: T]) -> int;
    expect(count(["a": 1.5, "b": 2.5]) == 2);
  )"));
}

TEST_CASE_FIXTURE(machine, "the keys of a dictionary can be enums and bools")
{
  vm.bind("flip", [](std::unordered_map<bool, state> states) {
    std::unordered_map<state, bool> result;
    for (auto [key, item] : states) {
      result[item] = key;
    }
    return result;
  });
  CHECK(exec(R"(
    enum State { Idle, Running }
    external flip(states: [bool: State]) -> [State: bool];
    expect(flip([true: State.Idle, false: State.Running])
           == [State.Idle: true, State.Running: false]);
  )"));
}

TEST_CASE_FIXTURE(machine, "a dictionary can contain vectors of dictionaries")
{
  vm.bind("same", [](std::unordered_map<int32_t, std::vector<ages>> all) { return all; });
  CHECK(exec(R"(
    external same(groups: [int: [[string: int]]]) -> [int: [[string: int]]];
    expect(same([1: [["a": 1], [:]], 2: []]) == [1: [["a": 1], [:]], 2: []]);
  )"));
}

TEST_CASE_FIXTURE(machine, "a dictionary of a script has to fit")
{
  vm.bind("read", [](std::unordered_map<uint8_t, int32_t>) {});
  CHECK(exec("external read(items: [int: int]); read([255: 1]);"));
  CHECK_FALSE(exec("external read(items: [int: int]); read([256: 1]);"));
  CHECK_FALSE(exec("external read(items: [string: int]); read([\"a\": 1]);"));
}

TEST_CASE_FIXTURE(machine, "arrays and dictionaries aren't the same")
{
  vm.bind("read", [](std::unordered_map<uint8_t, int32_t>) {});
  vm.bind("readItems", [](std::vector<int32_t>) {});
  CHECK_FALSE(exec("external read(items: [int]); read([]);"));
  CHECK_FALSE(exec("external readItems(items: [int: int]); readItems([:]);"));
}

TEST_CASE_FIXTURE(machine, "a dictionary of the host has to fit")
{
  vm.bind("badKey", [] { return std::unordered_map<float, int32_t>{{1.0f, 1}}; });
  vm.bind("badItem", [] {
    return std::unordered_map<std::string, int64_t>{{"a", int64_t(1) << 40}};
  });
  CHECK_FALSE(exec("external badKey() -> [int: int]; badKey();"));
  CHECK_FALSE(exec("external badItem() -> [string: int]; badItem();"));
}

TEST_CASE_FIXTURE(machine, "references are converted without a copy")
{
  std::vector<track> tracks;
  tracks.emplace_back("One");
  tracks.emplace_back("Two");
  std::vector<bool> flags = {true, false};
  jz::result<std::string> title = std::string("a title that is not short");
  vm.bind("tracks", [&]() -> const std::vector<track>& { return tracks; });
  vm.bind("first", [&]() -> track& { return tracks[0]; });
  vm.bind("flags", [&]() -> std::vector<bool>& { return flags; });
  vm.bind("title", [&]() -> jz::result<std::string>& { return title; });

  CHECK(exec(R"(
    struct Track { title: string }
    external tracks() -> [Track];
    external first() -> Track;
    external flags() -> [bool];
    external title() -> string;
    expect(tracks() == [Track { title: "One" }, Track { title: "Two" }]);
    expect(first().title == "One");
    expect(flags() == [true, false]);
    expect(title() == title());
  )"));
  CHECK(tracks[0].title == "One");
  CHECK(*title == "a title that is not short");
}

TEST_CASE_FIXTURE(machine, "a type can have a converter of its own")
{
  vm.bind("warmer", [](std::vector<celsius> all) {
    for (celsius& one : all) {
      one.degrees += 1;
    }
    return all;
  });
  CHECK(exec(R"(
    external warmer(degrees: [float]) -> [float];
    expect(warmer([1.0, 2.0]) == [2.0, 3.0]);
  )"));
}

struct keeping_machine : machine
{
  jz::value value;

  keeping_machine()
  {
    vm.bind("keep", [this](jz::value any) { value = std::move(any); });
  }

  /* What comes before the value are declarations that it needs */
  void
  keep(const std::string& text, const std::string& declarations = "")
  {
    CHECK(exec(declarations + " external keep<T>(value: T); keep(" + text + ");"));
  }
};

TEST_CASE_FIXTURE(keeping_machine, "a value can be null")
{
  keep("null");
  CHECK(value.is_null());
}

TEST_CASE_FIXTURE(keeping_machine, "a value has only its own type")
{
  keep("1");
  CHECK(value.as<int32_t>() == 1);
  CHECK_FALSE(value.as<std::string>());
  CHECK_FALSE(value.as<bool>());
  CHECK_FALSE(value.size());
}

TEST_CASE_FIXTURE(keeping_machine, "a value can be an array")
{
  keep("[1, 2]");
  CHECK(value.size() == 2);
  CHECK(value.item<int32_t>(1) == 2);
  CHECK_FALSE(value.item(2));
}

TEST_CASE_FIXTURE(keeping_machine, "a copy of a value outlives it")
{
  keep(R"("a" + "b")");
  jz::value copy = value;
  value = jz::value();
  CHECK(copy.as<std::string>() == "ab");
  CHECK(value.is_null());
}

TEST_CASE_FIXTURE(machine, "a function knows its type arguments")
{
  vm.bind("typeName", [](const jz::script& script) {
    return std::string(script.type_arg(0)->text);
  });
  CHECK(exec(R"(
    external typeName<T>() -> string;
    arrayName<T>(value: T) -> string { return typeName::<[T]>(); }
    expect(typeName::<[?float]>() == "[?float]");
    expect(arrayName(true) == "[bool]");
  )"));
}

TEST_CASE_FIXTURE(machine, "a type argument has an id")
{
  vm.bind("isInt", [](const jz::script& script) {
    return script.type_arg(0)->id == "int" && !script.type_arg(1);
  });
  CHECK(exec("external isInt<T>() -> bool; expect(isInt::<int>());"));
}

TEST_CASE_FIXTURE(machine, "a method knows its type arguments")
{
  vm.bind("Player.typeName", [](const jz::script& script, const jz::value&) {
    return std::string(script.type_arg(0)->text);
  });
  CHECK(exec(R"(
    struct Player { hp: int = 100 }
    struct Player impl { external typeName<T>() -> string; }
    expect(Player {}.typeName::<float>() == "float");
  )"));
}

TEST_CASE_FIXTURE(machine, "outside of a call, there are no type arguments")
{
  CHECK_FALSE(vm.load("test.jz", "").type_arg(0));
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

TEST_CASE_FIXTURE(machine, "small structs are converted like other structs")
{
  vm.bind("Vec2.scaled", [](vec2 self, float factor) {
    return vec2{self.x * factor, self.y * factor};
  });
  vm.bind("Player.moved", [](player self, const vec2& by) {
    self.position.x += by.x;
    self.position.y += by.y;
    return self;
  });

  CHECK(exec(R"(
    struct Vec2 { x: float, y: float }
    struct Player { name: string, position: Vec2, scores: [int], target: ?string }
    struct Vec2 impl { external scaled(factor: float) -> Vec2; }
    struct Player impl { external moved(by: Vec2) -> Player; }
    twice(by: Vec2) -> Vec2 { return by.scaled(2.0); }
    let by = Vec2 { x: 1.0, y: 2.0 };
    expect(twice(by) == Vec2 { x: 2.0, y: 4.0 });
    expect(by.scaled(3.0).y == 6.0);
    let ada = Player { name: "Ada", position: by, scores: [7], target: null };
    expect(ada.moved(by).position == twice(by));
    expect(ada.moved(by).moved(by).name == "Ada");
    expect(ada.position == by);
  )"));
}

TEST_CASE_FIXTURE(machine, "a struct behind a shared_ptr is copied")
{
  auto origin = std::make_shared<vec2>(vec2{1, 2});
  vm.bind("origin", [&] { return origin; });
  vm.bind("readOnly", [&]() -> std::shared_ptr<const vec2> { return origin; });
  CHECK(exec(R"(
    struct Vec2 { x: float, y: float }
    external origin() -> Vec2;
    external readOnly() -> ?Vec2;
    expect(origin() == Vec2 { x: 1.0, y: 2.0 });
    expect(readOnly() == origin());
  )"));
  CHECK(origin.use_count() == 1);
}

TEST_CASE_FIXTURE(machine, "a struct that the host keeps outlives the script")
{
  std::shared_ptr<const vec2> kept;
  vm.bind("keep", [&](std::shared_ptr<const vec2> any) { kept = std::move(any); });
  CHECK(exec(R"(
    struct Vec2 { x: float, y: float }
    external keep(point: ?Vec2);
    keep(Vec2 { x: 5.0, y: 0.0 });
  )"));
  CHECK((kept && kept->x == 5));
}

TEST_CASE_FIXTURE(machine, "an empty shared_ptr is null")
{
  auto kept = std::make_shared<const vec2>();
  vm.bind("none", [] { return std::shared_ptr<vec2>(); });
  vm.bind("keep", [&](std::shared_ptr<const vec2> any) { kept = std::move(any); });
  const std::string script = "struct Vec2 { x: float, y: float }";
  CHECK(exec(script + "external none() -> ?Vec2; expect(none() == null);"));
  CHECK(exec(script + "external keep(point: ?Vec2); keep(null);"));
  CHECK_FALSE(kept);
  CHECK_FALSE(exec(script + "external none() -> Vec2; none();"));
}

TEST_CASE_FIXTURE(machine, "a struct can contain itself")
{
  vm.bind("push", [](std::shared_ptr<node> list, int32_t number) {
    return node{number, std::move(list)};
  });
  vm.bind("sum", [](const node& list) {
    int32_t sum = list.number;
    for (auto next = list.next; next; next = next->next) {
      sum += next->number;
    }
    return sum;
  });

  CHECK(exec(R"(
    struct Node { number: int, next: ?Node }
    external push(list: ?Node, number: int) -> Node;
    external sum(list: Node) -> int;
    let list = push(push(null, 1), 2);
    expect(list == Node { number: 2, next: Node { number: 1, next: null } });
    expect(sum(push(list, 3)) == 6);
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
  CHECK(exec(R"(
    enum State { Idle, Running }
    external toggle(state: State) -> State;
    expect(toggle(State.Idle) == State.Running);
    expect(toggle(State.Running) == State.Idle);
  )"));
}

TEST_CASE_FIXTURE(machine, "a member has to exist on both sides")
{
  vm.bind("read", [](state) {});
  vm.bind("make", [](bool listed) { return listed ? state::unknown : state::unlisted; });
  const std::string script = R"(
    enum State { Idle, Running, Paused }
    external read(state: State);
    external make(listed: bool) -> State;
  )";
  CHECK_FALSE(exec(script + "read(State.Paused);"));
  CHECK_FALSE(exec(script + "make(true);"));
  CHECK_FALSE(exec(script + "make(false);"));
}

static const std::string event_script = R"(
  struct Vec2 { x: float, y: float }
  enum Event { Hit(amount: int, at: Vec2), Died, New }
  external twice(event: Event) -> Event;
  external history() -> [Event];
  let hit = Event.Hit(1, Vec2 { x: 2.0, y: 3.0 });
)";

struct event_machine : machine
{
  event_machine()
  {
    vm.bind("twice", [](event any) {
      if (hit* found = std::get_if<hit>(&any)) {
        found->amount *= 2;
      }
      return any;
    });
    vm.bind("history", [] { return std::vector<event>{hit{1, {2, 3}}, died{}}; });
  }
};

TEST_CASE_FIXTURE(event_machine, "enums with values are variants")
{
  CHECK(exec(event_script + R"(
    expect(twice(hit) == Event.Hit(2, Vec2 { x: 2.0, y: 3.0 }));
    expect(twice(Event.Died) == Event.Died);
  )"));
}

TEST_CASE_FIXTURE(event_machine, "a vector can contain variants")
{
  CHECK(exec(event_script + "expect(history() == [hit, Event.Died]);"));
}

TEST_CASE_FIXTURE(event_machine, "a variant needs the member of the script")
{
  CHECK_FALSE(exec(event_script + "twice(Event.New);"));
}

TEST_CASE_FIXTURE(event_machine, "a variant needs the values of the script")
{
  vm.bind("readOld", [](old_event) {});
  vm.bind("makeOld", [] { return old_event(old_hit{1}); });
  CHECK_FALSE(exec(event_script + "external readOld(event: Event); readOld(hit);"));
  CHECK_FALSE(exec(event_script + "external makeOld() -> Event; makeOld();"));
}

/* What a program could do to log or save any value */
static std::string
describe(const jz::value& value)
{
  std::string text;
  switch (value.kind()) {
    case JZ_KIND_NULL:
      return "null";
    case JZ_KIND_BOOL:
      return *value.as<bool>() ? "true" : "false";
    case JZ_KIND_INT:
      return std::to_string(*value.as<int32_t>());
    case JZ_KIND_FLOAT:
      return std::to_string(*value.as<float>()).substr(0, 4);
    case JZ_KIND_STRING:
      return "'" + *value.as<std::string>() + "'";
    case JZ_KIND_ARRAY:
      for (size_t i = 0; i < *value.size(); ++i) {
        text += describe(*value.item(i)) + ",";
      }
      return "[" + text + "]";
    case JZ_KIND_DICT:
      for (size_t i = 0; i < *value.size(); ++i) {
        auto [key, item] = *value.entry_at(i);
        text += describe(key) + ":" + describe(item) + ",";
      }
      return "[" + text + "]";
    case JZ_KIND_STRUCT:
    case JZ_KIND_ENUM:
      text = value.type()->text;
      if (auto member = value.member()) {
        text = text + "." + member->text;
      }
      for (size_t i = 0; auto field = value.field_at(i); ++i) {
        text = text + " " + field->first.text + "=" + describe(field->second);
      }
      return "{" + text + "}";
    case JZ_KIND_HANDLE:
      return std::string("handle ") + value.type()->text;
    case JZ_KIND_FUNCTION:
      return "function";
    default:
      return "nothing";
  }
}

using side = door::side;

TEST_CASE_FIXTURE(machine, "enum classes can be fields, items and optional")
{
  vm.bind("flip", [](const door& from) {
    door out = from;
    out.hinge = from.hinge == side::left ? side::right : side::left;
    out.locks.push_back(from.handle.value_or(side::right));
    out.handle.reset();
    return out;
  });
  CHECK(exec(R"(
    enum Side { Left, Right }
    struct Door { hinge: Side, locks: [Side], handle: ?Side }
    external flip(door: Door) -> Door;
    expect(flip(Door { hinge: Side.Left, locks: [Side.Left], handle: Side.Left })
           == Door { hinge: Side.Right, locks: [Side.Left, Side.Left], handle: null });
  )"));
}

TEST_CASE_FIXTURE(machine, "the numbers of an enum can be large, or have no class")
{
  vm.bind("farthest", []() -> jz::result<planet> { return planet::earth; });
  vm.bind("next", [](old_style) { return old_second; });
  CHECK(exec(R"(
    enum Planet { Mars, Earth }
    external farthest() -> Planet;
    expect(farthest() == Planet.Earth);
  )"));
  CHECK(exec(R"(
    enum Old { First, Second }
    external next(old: Old) -> Old;
    expect(next(Old.First) == Old.Second);
  )"));
}

TEST_CASE_FIXTURE(machine, "pairs can have enum classes")
{
  std::vector<std::pair<side, planet>> seen;
  vm.bind("see", [&](std::vector<std::pair<side, planet>> pairs) { seen = std::move(pairs); });
  CHECK(exec(R"(
    enum Side { Left, Right }
    enum Planet { Mars, Earth }
    external see(pairs: [Side: Planet]);
    see([Side.Right: Planet.Mars, Side.Left: Planet.Earth]);
  )"));
  CHECK(seen == std::vector<std::pair<side, planet>>{{side::right, planet::mars},
                                                     {side::left, planet::earth}});
}

static const char sides[] = R"(
  enum Side { Left, Right }
  other(side: Side) -> Side { return match side { Left => Side.Right, Right => Side.Left }; }
  find(sides: [Side], wanted: ?Side) -> ?Side {
    return sides.find((side: Side) => side == wanted);
  }
)";

TEST_CASE_FIXTURE(machine, "the host can call functions with enum classes")
{
  jz::script script = vm.load("test.jz", sides);
  CHECK(script.find<side(side)>("other")(side::right) == side::left);
  CHECK_FALSE(script.find<planet(planet)>("other"));

  auto find = script.find<std::optional<side>(std::vector<side>, std::optional<side>)>("find");
  CHECK(*find({side::left, side::right}, side::right) == side::right);
  CHECK_FALSE(*find({side::left}, side::right));
}

TEST_CASE_FIXTURE(machine, "a callback can take and return enum classes")
{
  jz::function<side(side)> turn;
  vm.bind("setTurn", [&](jz::function<side(side)> callback) { turn = std::move(callback); });
  CHECK(run(vm, sides + "external setTurn(callback: (Side) -> Side); setTurn(other);"s));
  CHECK(turn(side::left) == side::right);
}

TEST_CASE_FIXTURE(keeping_machine, "a value can have enum classes in it")
{
  keep("Door { hinge: Side.Right, locks: [Side.Left] }",
       "enum Side { Left, Right } struct Door { hinge: Side, locks: [Side] }");
  CHECK(value.field<side>("hinge") == side::right);
  CHECK(value.field("locks")->item<side>(0) == side::left);
  CHECK_FALSE(value.field<planet>("hinge"));
}

TEST_CASE_FIXTURE(machine, "the host can make a member of an enum")
{
  jz::script script = vm.load("test.jz", sides);
  CHECK(script.make(side::right)->member("Side") == jz::id("Right"));
  CHECK(script.make(side::right)->as<side>() == side::right);
}

TEST_CASE_FIXTURE(machine, "any value can be taken apart")
{
  std::string seen;
  vm.bind("see", [&](const jz::value& any) { seen = describe(any); });
  vm.bind("load", [] { return std::make_unique<texture>("a.png"); });
  const std::string script = R"(
    struct Vec2 { x: float, y: float }
    struct Empty {}
    enum Event { Hit(amount: int, by: ?Vec2), Died }
    enum State { Idle }
    external struct Texture;
    external see<T>(value: T);
    external load() -> Texture;
  )";
  auto see = [&](const std::string& value) {
    CHECK(exec(script + "see(" + value + ");"));
    return std::exchange(seen, "");
  };

  CHECK(see("null") == "null");
  CHECK(see("true") == "true");
  CHECK(see("-7") == "-7");
  CHECK(see("1.5") == "1.50");
  CHECK(see("\"a\"") == "'a'");
  CHECK(see("[[1], [2, 3]]") == "[[1,],[2,3,],]");
  CHECK(see("[\"z\": 1, \"a\": 2]") == "['z':1,'a':2,]");
  CHECK(see("Vec2 { y: 1.0, x: 2.0 }") == "{Vec2 x=2.00 y=1.00}");
  CHECK(see("Empty {}") == "{Empty}");
  CHECK(see("Event.Died") == "{Event.Died}");
  CHECK(see("Event.Hit(3, null)") == "{Event.Hit amount=3 by=null}");
  CHECK(see("Event.Hit(3, Vec2 { x: 0.0, y: 0.0 })")
        == "{Event.Hit amount=3 by={Vec2 x=0.00 y=0.00}}");
  CHECK(see("[State.Idle: [1]]") == "[{State.Idle}:[1,],]");
  CHECK(see("load()") == "handle Texture");
  CHECK(see("(n: int) => n") == "function");
}

TEST_CASE("null has no parts")
{
  jz::value null;
  CHECK(null.kind() == JZ_KIND_NULL);
  CHECK_FALSE(null.type());
  CHECK_FALSE(null.member());
  CHECK_FALSE(null.field_at(0));
  CHECK_FALSE(null.entry_at(0));
  CHECK_FALSE(null.entry(1));
}

TEST_CASE_FIXTURE(keeping_machine, "a dictionary is searched by key")
{
  keep(R"(["a": 1, "b": 2])");
  CHECK(value.size() == 2);
  CHECK(value.entry<int32_t>("b") == 2);
  CHECK(value.entry<int32_t>(std::string("a")) == 1);
  CHECK(value.entry("a")->as<int32_t>() == 1);
  CHECK(value.entry<int32_t>(value.entry_at(1)->first) == 2);
}

TEST_CASE_FIXTURE(keeping_machine, "a key that doesn't fit finds nothing")
{
  keep(R"(["a": 1])");
  CHECK_FALSE(value.entry("c"));
  CHECK_FALSE(value.entry(1));
  CHECK_FALSE(value.entry<std::string>("a"));
  CHECK_FALSE(value.item(0));
}

TEST_CASE_FIXTURE(keeping_machine, "a key can be a number")
{
  keep("[3: [1], 4: []]");
  CHECK(value.entry(3)->size() == 1);
  CHECK_FALSE(value.entry("3"));
}

TEST_CASE_FIXTURE(keeping_machine, "a key can be a member of an enum")
{
  keep("[State.Running: 5]", "enum State { Idle, Running }");
  CHECK(value.entry<int32_t>(state::running) == 5);
  CHECK_FALSE(value.entry(state::idle));
}

TEST_CASE_FIXTURE(keeping_machine, "an empty dictionary has no keys")
{
  keep("cast::<[string: int]>([:])");
  CHECK(value.size() == 0);
  CHECK_FALSE(value.entry("a"));
}

using entries = std::vector<std::pair<std::string, int32_t>>;

TEST_CASE_FIXTURE(machine, "pairs keep the order of a dictionary")
{
  entries seen;
  vm.bind("turn", [&](entries pairs) {
    seen = pairs;
    std::reverse(pairs.begin(), pairs.end());
    return pairs;
  });
  CHECK(exec(R"(
    external turn(pairs: [string: int]) -> [string: int];
    expect(turn(["z": 1, "a": 2, "m": 3]).toString() == "{\"m\":3,\"a\":2,\"z\":1}");
  )"));
  CHECK(seen == entries{{"z", 1}, {"a", 2}, {"m", 3}});
}

TEST_CASE_FIXTURE(machine, "pairs need a dictionary")
{
  vm.bind("turn", [](entries pairs) { return pairs; });
  CHECK_FALSE(vm.load("test.jz", "external turn(pairs: [int]) -> [string: int];"));
}

TEST_CASE_FIXTURE(keeping_machine, "an empty array isn't an empty dictionary")
{
  keep("cast::<[int]>([])");
  CHECK(value.as<std::vector<int32_t>>());
  CHECK_FALSE(value.as<entries>());
  CHECK_FALSE(value.as<ages>());

  keep("cast::<[string: int]>([:])");
  CHECK(value.as<entries>());
  CHECK_FALSE(value.as<std::vector<int32_t>>());
}

TEST_CASE_FIXTURE(machine, "a machine from C takes functions of C++")
{
  CHECK(jz::bind(vm.get(), "twice", [](int32_t n) { return n * 2; }));
  CHECK(exec("external twice(n: int) -> int; expect(twice(4) == 8);"));
  CHECK_FALSE(jz::bind(nullptr, "twice", [](int32_t n) { return n; }));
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
        return std::string(any.member()->text);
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

static const std::string texture_script = R"(
  external struct Texture;
  struct Texture impl {
    external path() -> string;
    external width() -> int;
    external resize(width: int);
  }
  external load(path: string) -> ?Texture;
)";

struct texture_machine : machine
{
  texture_machine()
  {
    vm.bind("load", [](std::string path) {
      return path.empty() ? nullptr : std::make_unique<texture>(path);
    });
    vm.bind("Texture.path", &texture::path);
    vm.bind("Texture.width", &texture::width);
    vm.bind("Texture.resize", &texture::resize);
  }
};

TEST_CASE_FIXTURE(texture_machine, "a script owns the handles that it gets as unique_ptr")
{
  CHECK(exec(texture_script + R"(let image = load("a.png"); expect(image != null);)"));
  CHECK(texture::live == 0);
}

TEST_CASE_FIXTURE(texture_machine, "a handle has the methods and fields of its class")
{
  CHECK(exec(texture_script + R"(
    let image = load("a.png");
    if image != null {
      image.resize(32);
      expect(image.width() == 32);
      expect(image.path() == "a.png");
    }
  )"));
}

TEST_CASE_FIXTURE(texture_machine, "an empty unique_ptr is null")
{
  vm.bind("isNull", [](const texture* image) { return !image; });
  CHECK(exec(texture_script + R"(
    external isNull(texture: ?Texture) -> bool;
    expect(isNull(load("")));
    expect(!isNull(load("a.png")));
  )"));
}

TEST_CASE_FIXTURE(texture_machine, "a dictionary can contain handles")
{
  vm.bind("loadAll", [] {
    std::unordered_map<std::string, std::vector<std::unique_ptr<texture>>> all;
    all["images"].push_back(std::make_unique<texture>("a.png"));
    all["images"].push_back(std::make_unique<texture>("b.png"));
    return all;
  });
  CHECK(exec(texture_script + R"(
    external loadAll() -> [string: [Texture]];
    expect(loadAll()["images"] != null);
  )"));
  CHECK(texture::live == 0);
}

TEST_CASE_FIXTURE(texture_machine, "a handle is released when the script can't take it")
{
  CHECK_FALSE(exec(R"(external load(path: string) -> int; load("a.png");)"));
  CHECK(texture::live == 0);
}

struct sharing_machine : machine
{
  std::shared_ptr<texture> cached = std::make_shared<texture>("a.png");
  std::shared_ptr<const texture> kept;

  sharing_machine()
  {
    vm.bind("load", [this] { return cached; });
    vm.bind("same", [](std::shared_ptr<texture> image) { return image; });
    vm.bind("keep", [this](const std::shared_ptr<const texture>& image) { kept = image; });
  }

  bool
  share(const std::string& script)
  {
    return exec(R"(
      external struct Texture;
      external load() -> Texture;
      external same(image: ?Texture) -> ?Texture;
      external keep(image: ?Texture);
    )" + script);
  }
};

TEST_CASE_FIXTURE(sharing_machine, "a script shares the handles that it gets as shared_ptr")
{
  vm.bind("owners", [](const std::shared_ptr<texture>& image) { return image.use_count(); });
  CHECK(share(R"(
    external owners(image: Texture) -> int;
    expect(owners(load()) == 3); // The host, the script and the argument
  )"));
  CHECK(cached.use_count() == 1);
}

TEST_CASE_FIXTURE(sharing_machine, "a shared handle stays the same")
{
  CHECK(share("let image = load(); expect(same(image) == image && load() == image);"));
}

TEST_CASE_FIXTURE(sharing_machine, "a shared handle can be null")
{
  vm.bind("none", [] { return std::shared_ptr<texture>(); });
  CHECK(share("external none() -> ?Texture; expect(none() == null && same(null) == null);"));
}

TEST_CASE_FIXTURE(sharing_machine, "the host can keep a shared handle after the script ends")
{
  vm.bind("create", [] { return std::make_shared<texture>("b.png"); });
  CHECK(share("external create() -> Texture; keep(create());"));
  CHECK((kept && kept->path() == "b.png"));
  CHECK(kept.use_count() == 1);
  CHECK(share("keep(null);"));
  CHECK_FALSE(kept);
}

TEST_CASE_FIXTURE(sharing_machine, "a handle of a unique_ptr can't be shared")
{
  vm.bind("unique", [] { return std::make_unique<texture>("c.png"); });
  CHECK(share("external unique() -> Texture; unique();"));
  CHECK_FALSE(share("external unique() -> Texture; keep(unique());"));
}

TEST_CASE_FIXTURE(sharing_machine, "a shared handle is released when the script can't take it")
{
  CHECK_FALSE(exec("external load() -> int; load();"));
  CHECK_FALSE(exec("external struct Texture; external load() -> int; load();"));
  CHECK(cached.use_count() == 1);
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
  std::string library = R"(export hello() -> string { return "hello"; })";
  CHECK(vm.set_loader([&](std::string_view path) {
    return path == "json.jz" ? std::optional(library) : std::nullopt;
  }));

  CHECK(exec(R"(import json; expect(json.hello() == "hello");)"));
  CHECK_FALSE(exec("import other;"));
}

static const std::string option_script = "enum Option<T> { None, Some(value: T) }";

TEST_CASE_FIXTURE(machine, "a generic enum goes in and out")
{
  vm.bind("half", [](option<int> from) -> option<int> {
    const found<int>* number = std::get_if<found<int>>(&from);
    return number ? option<int>(found<int>{number->value / 2}) : from;
  });
  CHECK(exec(option_script + R"(
    external half(from: Option<int>) -> Option<int>;
    expect(half(Option.Some(4)) == Option.Some(2));
    expect(half(Option.None) == Option.None);
  )"));
}

TEST_CASE_FIXTURE(machine, "a generic enum can have different types")
{
  vm.bind("first", [](const option<std::vector<std::string>>& from) -> option<std::string> {
    return found<std::string>{std::get<1>(from).value.at(0)};
  });
  CHECK(exec(option_script + R"(
    external first(from: Option<[string]>) -> Option<?string>;
    expect(first(Option.Some(["a"])) == Option.Some("a"));
  )"));
}

TEST_CASE_FIXTURE(machine, "a generic enum of the host has to fit")
{
  vm.bind("wrong", []() -> option<std::string> { return found<std::string>{"one"}; });
  CHECK_FALSE(exec(option_script + "external wrong() -> Option<int>; wrong();"));
}

TEST_CASE_FIXTURE(machine, "the host can call a function with a generic enum")
{
  jz::script script = vm.load("test.jz", option_script + R"(
    twice(from: Option<int>) -> Option<int> {
      return match from { Some(n) => Option.Some(n * 2), None => from };
    }
  )");
  std::optional<option<int>> result = script.find<option<int>(option<int>)>("twice")(found<int>{4});
  CHECK((result && std::get<1>(*result).value == 8));
  auto mistaken = script.find<option<int>(option<std::string>)>("twice");
  CHECK((!mistaken || !mistaken(found<std::string>{"4"})));
}

/* The functions in C must not trust the declarations of another library */
struct library_machine : machine
{
  /* Every call has to fail */
  void
  check(const std::string& name, const std::string& library, std::vector<std::string> calls)
  {
    vm.set_loader([library](std::string_view) { return std::optional(library); });
    for (const std::string& call : calls) {
      CAPTURE(call);
      CHECK_FALSE(run(vm, "import " + name + "; " + name + "." + call + ";"));
    }
  }
};

TEST_CASE_FIXTURE(library_machine, "a wrong declaration of `json` is an error")
{
  check("json", R"(
    export external encode() -> string;
    export external pretty(value: int, indent: int) -> string;
  )", {"encode()", "pretty(1, 2)"});
  check("json", R"(
    export enum Result { Ok, Failed }
    export external decode<T>(text: T) -> Result;
  )", {"decode(1)", R"(decode("1"))"});
}

TEST_CASE_FIXTURE(library_machine, "a wrong declaration of `syntax` is an error")
{
  check("syntax", R"(
    export struct Token { kind: int }
    export enum Node { Token(token: Token), Rule }
    export enum ParseResult { Ok(root: Node) }
    export external parse(source: string) -> ParseResult;
    export external tokenize() -> int;
  )", {R"(parse(""))", R"(parse("let"))", "tokenize()"});
}

TEST_CASE_FIXTURE(library_machine, "a wrong declaration of `math` is an error")
{
  check("math", R"(
    export trait Number { half() -> int; }
    export external sqrt(x: int) -> float;
    export external pow(x: float) -> float;
    export external max<T>(a: T, b: T) -> T;
    export external min<T>(a: T) -> T;
    export external abs<T>(a: T) -> T;
    half<T: Number>(a: T) -> int { return a.half(); }
  )", {"sqrt(4)", "pow(1.0)", R"(max("a", "b"))", "min(1)", R"(abs("a"))"});
}

TEST_CASE_FIXTURE(library_machine, "a wrong declaration of `fs` is an error")
{
  check("fs", R"(
    export enum ReadResult { Ok, Failed }
    export external normalize(path: int) -> int;
    export external read(path: string) -> ReadResult;
    export external write(path: string) -> int;
    export external exists() -> bool;
    export external remove(path: string) -> int;
    export external list(path: string) -> int;
    export external createDirectory() -> int;
  )", {"normalize(1)", R"(read("json.jz"))", R"(read("missing"))", R"(write(""))", "exists()",
       R"(remove(""))", R"(list("."))", R"(list("missing"))", "createDirectory()"});
}

TEST_CASE_FIXTURE(machine, "`print` can be replaced")
{
  std::string printed;
  vm.bind("print", [&](std::string_view text) { printed += text; });
  CHECK(exec(R"(print("a"); print("é");)"));
  CHECK(printed == "aé");
}

TEST_CASE_FIXTURE(machine, "`input` can be replaced")
{
  std::optional<std::string> answer = "Ada";
  vm.bind("input", [&] { return std::exchange(answer, std::nullopt); });
  CHECK(exec(R"(expect(input() == "Ada"); expect(input() == null);)"));
}

TEST_CASE_FIXTURE(machine, "`prompt` can be replaced")
{
  std::string asked;
  vm.bind("prompt", [&](std::string_view text) {
    asked += text;
    return std::optional("Bob"s);
  });
  CHECK(exec(R"(expect(prompt("Name? ") == "Bob");)"));
  CHECK(asked == "Name? ");
}

TEST_CASE_FIXTURE(machine, "a method of arrays can't be replaced")
{
  vm.bind("find", [] { return 0; });
  CHECK(exec("expect([1, 2].find((n: int) => n > 1) == 2);"));
}

TEST_CASE_FIXTURE(machine, "loaded scripts keep a function that was replaced")
{
  auto first = std::make_shared<int>(0);
  auto second = std::make_shared<int>(0);
  vm.bind("count", [first] { ++*first; });
  vm.bind("replace", [&] { return vm.bind("count", [second] { ++*second; }); });

  const char* text = "external count(); external replace() -> bool; replace(); count();";
  jz::script script = vm.load("test.jz", text);
  CHECK(script.run());
  CHECK(*first == 1);
  CHECK(*second == 0);
  CHECK(first.use_count() == 2);

  script = jz::script();
  CHECK(first.use_count() == 1);
  CHECK(run(vm, text));
  CHECK(*second == 1);
}

static const char* const game = R"(
  struct World { time: float = 0.0, hits: [int] = [] }
  enum Event { Hit(amount: int), Died }
  start() -> World { return World {}; }
  update(world: World, dt: float) -> World {
    return World { ..world, time: world.time + dt };
  }
  hit(world: World, amount: int) -> World {
    return World { ..world, hits: [..world.hits, amount] };
  }
  lastEvent() -> Event { return Event.Hit(7); }
  divide(a: int, b: int) -> int { return a / b; }
  nest(n: int) -> int { return 1 + nest(n); }
  adder(n: int) -> (int) -> int { return (m: int) => n + m; }
  first<T>(items: [T]) -> T { return items[0]; }
  struct Counter { count: int = 0 }
  struct Counter impl {
    next(by: int) -> Counter { return Counter { count: self.count + by }; }
  }
)";

struct counter
{
  int32_t count;
};

template <>
inline constexpr auto jz::type_of<counter> =
  jz::as_struct("Counter", jz::field("count", &counter::count));

TEST_CASE_FIXTURE(machine, "the host keeps the state of a script")
{
  jz::script script = vm.load("game.jz", game);
  auto start = script.find<jz::value()>("start");
  auto update = script.find<jz::value(jz::value, float)>("update");
  auto hit = script.find<jz::value(jz::value, int32_t)>("hit");
  CHECK((start && update && hit));

  std::optional<jz::value> world = start();
  for (int i = 0; world && i < 4; ++i) {
    world = update(std::move(*world), 0.25f);
  }
  CHECK(world);
  CHECK(world->field<float>("time") == 1.0f);

  std::optional<jz::value> next = hit(*world, 3);
  CHECK(next);
  next = hit(std::move(*next), 4);
  CHECK(next);
  CHECK(next->field<std::vector<int32_t>>("hits") == std::vector{3, 4});
  CHECK(world->field<std::vector<int32_t>>("hits") == std::vector<int32_t>());
}

TEST_CASE_FIXTURE(machine, "a method is found by its full name")
{
  jz::script script = vm.load("game.jz", game);
  auto next = script.find<counter(counter, int32_t)>("Counter.next");
  CHECK(next(counter{2}, 3)->count == 5);
}

TEST_CASE_FIXTURE(machine, "other names aren't functions")
{
  jz::script script = vm.load("game.jz", game);
  for (const char* name : {"missing", "first", "first<int>", "World", "World.time",
                           "World.hits", "closure", "<main>", "print", ""}) {
    CAPTURE(name);
    CHECK_FALSE(script.find<void()>(name));
  }
}

TEST_CASE_FIXTURE(machine, "a call of a missing function fails")
{
  CHECK_FALSE(vm.load("game.jz", game).find<void()>("missing")());
  CHECK_FALSE(jz::script().find<void()>("start"));
}

TEST_CASE_FIXTURE(machine, "a function of an imported file is found")
{
  vm.set_loader([](std::string_view path) {
    return path == "main.jz" ? std::optional("import tools;"s)
         : path == "tools.jz"
           ? std::optional("twice(n: int) -> int { return n * 2; }"s)
           : std::nullopt;
  });
  CHECK(vm.load("main.jz").find<int32_t(int32_t)>("twice")(4) == 8);
}

TEST_CASE_FIXTURE(machine, "calls with wrong types fail")
{
  jz::script script = vm.load("game.jz", game);
  CHECK(script.find<int32_t(int32_t, int32_t)>("divide")(6, 3) == 2);
  CHECK_FALSE(script.find<int32_t(int32_t, float)>("divide")(6, 3));
  CHECK_FALSE(script.find<int32_t(int32_t)>("divide")(6));
  CHECK_FALSE(script.find<std::string(int32_t, int32_t)>("divide")(6, 3));
  CHECK_FALSE(script.find<int32_t(int64_t, int32_t)>("divide")(int64_t(1) << 40, 3));
}

TEST_CASE_FIXTURE(machine, "a script works after a call fails")
{
  jz::script script = vm.load("game.jz", game);
  auto divide = script.find<int32_t(int32_t, int32_t)>("divide");
  CHECK_FALSE(divide(1, 0));
  CHECK_FALSE(script.find<int32_t(int32_t)>("nest")(1));
  CHECK(divide(4, 2) == 2);
}

struct divide_machine : machine
{
  jz::script other = vm.load("game.jz", game);
  jz::function<int32_t(int32_t, int32_t)> divide = other.find<int32_t(int32_t, int32_t)>("divide");
};

TEST_CASE_FIXTURE(divide_machine, "a function of the host can call another script")
{
  vm.bind("divide", [&](int32_t a, int32_t b) { return divide(a, b).value_or(-1); });
  CHECK(exec(R"(
    external divide(a: int, b: int) -> int;
    let text = "a" + "b";
    let parts = [1, 0, 2].map((n: int) => text + divide(4, n).toString());
    expect(parts == ["ab4", "ab-1", "ab2"]);
  )"));
}

TEST_CASE_FIXTURE(divide_machine, "a function of the host can fail after another script did")
{
  vm.bind("divide", [&](int32_t a, int32_t b) -> jz::result<int32_t> {
    if (auto quotient = divide(a, b)) {
      return *quotient;
    }
    return jz::error("The other script failed");
  });
  const std::string script = "external divide(a: int, b: int) -> int;";
  CHECK_FALSE(exec(script + "[1, 0].map((n: int) => divide(4, n));"));
  CHECK(exec(script + "expect(divide(4, 2) == 2);"));
}

TEST_CASE_FIXTURE(machine, "a script can call itself through the host, but not forever")
{
  jz::function<int32_t(int32_t)> again;
  vm.bind("again", [&](int32_t n) { return again(n).value_or(-1); });
  jz::script script = vm.load("again.jz", R"(
    external again(n: int) -> int;
    down(n: int) -> int { if n == 0 { return 0; } return 1 + again(n - 1); }
  )");
  again = script.find<int32_t(int32_t)>("down");
  CHECK(again(100) == 100);
  CHECK(again(1000) != 1000);
  CHECK(again(100) == 100);
}

TEST_CASE_FIXTURE(machine, "a callback doesn't need a result")
{
  std::vector<jz::function<void(int32_t)>> handlers;
  std::vector<int32_t> seen;
  vm.bind("onHit", [&](jz::function<void(int32_t)> handler) {
    handlers.push_back(std::move(handler));
  });
  vm.bind("see", [&](int32_t amount) { seen.push_back(amount); });
  CHECK(exec(R"(
    external onHit(handler: (int));
    external see(amount: int);
    onHit((amount: int) => see(amount + 1));
    onHit(see);
  )"));
  for (const auto& handler : handlers) {
    CHECK(handler(5));
  }
  CHECK(seen == std::vector<int32_t>{6, 5});
}

TEST_CASE_FIXTURE(machine, "a callback without a result can fail")
{
  jz::function<void(int32_t)> stop;
  vm.bind("onHit", [&](jz::function<void(int32_t)> handler) { stop = std::move(handler); });
  CHECK(exec("external onHit(handler: (int)); onHit((n: int) => { let item = [0][n]; });"));
  CHECK(stop(0));
  CHECK_FALSE(stop(1));
}

TEST_CASE_FIXTURE(machine, "a function can return one without a result")
{
  int32_t seen = 0;
  vm.bind("see", [&](int32_t amount) { seen = amount; });
  jz::script script = vm.load("test.jz", R"(
    external see(amount: int);
    later(amount: int) -> () { return () => see(amount); }
  )");
  auto later = script.find<jz::function<void()>(int32_t)>("later");
  CHECK((*later(7))());
  CHECK(seen == 7);
  CHECK_FALSE(script.find<jz::function<int32_t()>(int32_t)>("later"));
}

TEST_CASE_FIXTURE(machine, "a callback without a result needs a type without one")
{
  vm.bind("onHit", [](jz::function<void(int32_t)>) {});
  CHECK_FALSE(vm.load("test.jz", "external onHit(handler: (int) -> int);"));
}

TEST_CASE_FIXTURE(machine, "the host keeps a callback of a script")
{
  jz::function<int32_t(int32_t)> handler;
  vm.bind("onHit", [&](jz::function<int32_t(int32_t)> callback) { handler = std::move(callback); });
  CHECK(exec(R"(
    external onHit(handler: (int) -> int);
    let bonus = 10;
    onHit((amount: int) => amount + bonus);
  )"));
  CHECK(handler(5) == 15);
}

TEST_CASE_FIXTURE(machine, "a function that a script returned outlives it")
{
  jz::script script = vm.load("game.jz", game);
  auto adder = script.find<jz::function<int32_t(int32_t)>(int32_t)>("adder")(2);
  script = jz::script();
  CHECK(adder);
  CHECK((*adder)(3) == 5);
}

TEST_CASE("values outlive their script and their machine")
{
  std::optional<jz::value> event;
  std::optional<jz::value> world;
  jz::function<jz::value()> start;
  jz::script script;
  {
    jz::vm vm;
    script = vm.load("game.jz", game);
    start = script.find<jz::value()>("start");
    world = start();
    event = script.find<jz::value()>("lastEvent")();
  }
  CHECK_FALSE(start());
  CHECK_FALSE(script.run());

  script = jz::script();
  start = {};
  CHECK((world && event));
  CHECK(world->field<float>("time") == 0.0f);
  CHECK(event->member()->id == "Hit");
  CHECK(event->field<int32_t>("amount") == 7);
}

TEST_CASE("a function can own values of the script that uses it")
{
  jz::vm vm;
  auto kept = std::make_shared<std::vector<jz::value>>();
  vm.bind("keep", [kept](jz::value value) { kept->push_back(std::move(value)); });
  CHECK(run(vm, R"(
    struct Item { name: string }
    enum State { Idle }
    external keep<T>(value: T);
    keep(Item { name: "a" });
    keep(State.Idle);
    keep(() => 1);
  )"));
  CHECK(kept->size() == 3);
}

TEST_CASE_FIXTURE(machine, "another version of a script doesn't take the state")
{
  std::optional<jz::value> state = vm.load("game.jz", game).make(counter{1});
  jz::script script = vm.load("game.jz", game);
  CHECK(state);
  CHECK_FALSE(script.find<jz::value(jz::value, int32_t)>("Counter.next")(*state, 1));
}

TEST_CASE_FIXTURE(machine, "the host moves the state to another version of a script")
{
  std::optional<jz::value> state = vm.load("game.jz", game).make(counter{1});
  jz::script script = vm.load("game.jz", game);
  state = script.make(*state->as<counter>());
  auto next = script.find<jz::value(jz::value, int32_t)>("Counter.next");
  CHECK(next(*state, 1)->field<int32_t>("count") == 2);
}

TEST_CASE_FIXTURE(machine, "the host can only make types of the script")
{
  jz::script script = vm.load("game.jz", game);
  CHECK_FALSE(script.make(track("missing")));
  CHECK(script.make("text")->as<std::string>() == "text");
}

/* The texts of a report don't outlive the reporter */
struct problem
{
  jz_report_kind kind;
  std::string file;
  uint32_t line;
  uint32_t column;
  std::string function;
  std::string message;
  std::string text;

  explicit problem(const jz_report& report)
    : kind(report.kind), file(report.file ? report.file : ""), line(report.line),
      column(report.column), function(report.function ? report.function : ""),
      message(report.message), text(report.text) {}
};

struct reporting_machine : machine
{
  std::vector<problem> problems;

  reporting_machine()
  {
    vm.set_reporter([this](const jz_report& report) { problems.emplace_back(report); });
  }

  /* Every text since the last call, each on a line */
  std::string
  reported()
  {
    std::string texts;
    for (const problem& one : problems) {
      texts += one.text + "\n";
    }
    problems.clear();
    return texts;
  }
};

TEST_CASE_FIXTURE(reporting_machine, "mistakes in the grammar are reported")
{
  auto load = [&](const char* text) {
    CHECK_FALSE(vm.load("game.jz", text));
    return reported();
  };
  CHECK(load("let a = ;") == "Error at game.jz:1:9: Expected an expression after `=`\n");
  CHECK(load("let a = 1") == "Error at game.jz:1:10: Expected `;` after `1`\n");
  CHECK(load("\n  let a = \"b;") == "Error at game.jz:2:14: Unterminated string\n");
  CHECK(load("// \xff") == "Error at game.jz:1:4: Invalid UTF-8\n");
  CHECK(load("\nlet s = \"é\xff\";") == "Error at game.jz:2:11: Invalid UTF-8\n");
}

TEST_CASE_FIXTURE(reporting_machine, "every mistake in the types is reported")
{
  CHECK_FALSE(vm.load("game.jz", "let a: int = \"\";\nb;"));
  CHECK(reported()
        == "Error at game.jz:1:14: The value of `a` must be int, not string\n"
           "Error at game.jz:2:1: Unknown name `b`\n");
}

TEST_CASE_FIXTURE(reporting_machine, "a missing function of the host is reported")
{
  CHECK_FALSE(vm.load("game.jz", "external f();"));
  CHECK(reported() == "Error at game.jz:1:10: The host has no function `f`\n");
}

TEST_CASE_FIXTURE(reporting_machine, "a mistake in an import has its file")
{
  vm.set_loader([](std::string_view path) {
    return path == "broken.jz" ? std::optional("let = 1;"s) : std::nullopt;
  });
  CHECK_FALSE(vm.load("game.jz", "import broken;"));
  CHECK(reported() == "Error at broken.jz:1:5: Expected a name after `let`\n");
  CHECK_FALSE(vm.load("game.jz", "import gone;"));
  CHECK(reported() == "Error at game.jz:1:8: Can't read the module `gone` from gone.jz\n");
}

TEST_CASE_FIXTURE(reporting_machine, "a missing script is reported without a line")
{
  CHECK_FALSE(vm.load("gone.jz"));
  CHECK(problems.size() == 1);
  CHECK(problems[0].file == "gone.jz");
  CHECK(problems[0].line == 0);
  CHECK(reported() == "Error: Can't read gone.jz\n");
}

TEST_CASE_FIXTURE(reporting_machine, "the report of a mistake has all parts of the text")
{
  CHECK_FALSE(vm.load("game.jz", "let a: int = \"\";"));
  CHECK(problems.size() == 1);
  CHECK(problems[0].kind == JZ_REPORT_LOAD);
  CHECK(problems[0].file == "game.jz");
  CHECK(problems[0].line == 1);
  CHECK(problems[0].column == 14);
  CHECK(problems[0].function == "");
  CHECK(problems[0].message == "The value of `a` must be int, not string");
}

struct calling_machine : machine
{
  std::vector<std::string> callers;
  size_t hidden = 0;
  jz::script script;

  calling_machine()
  {
    vm.set_reporter([this](const jz_report& report) {
      callers.clear();
      hidden = report.hidden_caller_count;
      for (size_t i = 0; i < report.caller_count; ++i) {
        const jz_caller& caller = report.callers[i];
        callers.push_back(caller.file + ":"s + std::to_string(caller.line) + " " + caller.function);
      }
    });
    script = vm.load("game.jz",
                     "half(n: int) -> int { return n / (n - n); }\n"
                     "start() {\n"
                     "  [1].map((n: int) => half(n) + 1);\n"
                     "}\n"
                     "again(n: int) -> int { return 1 + again(n); }\n");
  }
};

TEST_CASE_FIXTURE(calling_machine, "a problem has the functions that led to it")
{
  CHECK_FALSE(script.find<void()>("start")());
  CHECK(callers == std::vector<std::string>{"game.jz:3 start"});
  CHECK(hidden == 0);
}

TEST_CASE_FIXTURE(calling_machine, "a problem can have no callers")
{
  callers = {"the one before"};
  CHECK_FALSE(script.find<int(int)>("half")(1));
  CHECK(callers.empty());

  callers = {"the one before"};
  CHECK_FALSE(vm.load("game.jz", "let a = ;"));
  CHECK(callers.empty());
}

TEST_CASE_FIXTURE(calling_machine, "only the last callers are in a report")
{
  CHECK_FALSE(script.find<int(int)>("again")(1));
  CHECK(callers.size() == 10);
  CHECK(hidden > 1000);
}

struct package_machine : reporting_machine
{
  std::string seen;

  package_machine()
  {
    vm.bind("see", [this](std::string text) { seen = std::move(text); });
    vm.add_packages(TESTS "/packages/nothing"); /* Doesn't exist, which is fine */
    vm.add_packages(TESTS "/packages/option/");
    vm.add_packages(TESTS "/packages/packages");
  }

  void
  use_loader()
  {
    vm.set_loader([](std::string_view path) -> std::optional<std::string> {
      if (path == "helper.jz") {
        return "export help() -> string { return \"the program\"; }"s;
      }
      if (path == "engine.jz") {
        return "export engineVersion() -> int { return 7; }"s;
      }
      return std::nullopt;
    });
  }

  std::string
  see(const std::string& import, const std::string& call)
  {
    CHECK(vm.load("game.jz", import + "external see(text: string); see(" + call + ");").run());
    return seen;
  }
};

TEST_CASE_FIXTURE(reporting_machine, "a package needs a directory")
{
  CHECK_FALSE(vm.load("game.jz", "import helper;"));
  CHECK(reported()
        == "Error at game.jz:1:8: Can't read the module `helper` from helper.jz\n");
}

TEST_CASE_FIXTURE(package_machine, "the first directory with a package wins")
{
  CHECK(see("import helper;", "helper.help()") == "the option");
  CHECK(see("import hello;", "greet(\"Ada\")") == "Hello Ada");
}

TEST_CASE_FIXTURE(package_machine, "a file of the program comes before a package")
{
  use_loader();
  CHECK(see("import helper; import url;", "help()") == "the program");
}

TEST_CASE_FIXTURE(package_machine, "a package can import a file of the program")
{
  use_loader();
  CHECK(see("import tool;", "tool.version().toString()") == "7");
}

TEST_CASE_FIXTURE(package_machine, "a package can't replace the library")
{
  use_loader();
  CHECK_FALSE(vm.load("game.jz", "import fs;"));
  CHECK(reported() == "Error at game.jz:1:8: Can't read the module `fs` from fs.jz\n");
}

TEST_CASE_FIXTURE(reporting_machine, "a program can't build packages by default")
{
  vm.add_packages(TESTS "/native/packages");
  CHECK_FALSE(vm.load("game.jz", "import hello;"));
  CHECK(problems.size() == 1);
  CHECK(problems[0].message.starts_with("The package `fast` has no library for "));
  CHECK(problems[0].message.ends_with(", and this program can't build it"));
}

TEST_CASE_FIXTURE(reporting_machine, "a package needs no library if the program has its functions")
{
  int32_t seen = 0;
  vm.add_packages(TESTS "/native/packages");
  vm.bind("see", [&](int32_t n) { seen = seen * 100 + n; });
  vm.bind("hello.add", [](int32_t a, int32_t b) { return 10 * (a + b); });
  vm.bind("hello.half", [](int32_t n) { return n / 2; });
  vm.bind("fast.twice", [](int32_t n) { return 20 * n; });
  vm.bind("fast.each", [](jz::value items, jz::value) { return items; });
  for (const char* name : {"fast.newCounter", "fast.Counter.next", "fast.swap", "fast.typeName"}) {
    CHECK(jz_vm_register(vm.get(), name, nullptr, [](auto...) { return false; }, nullptr, nullptr));
  }
  CHECK(run(vm, "import hello; external see(n: int); see(hello.add(1, 2)); see(hello.double(3));"));
  CHECK(problems.empty());
  CHECK(seen == 3060);
}

TEST_CASE_FIXTURE(reporting_machine, "the report of a failure has all parts of the text")
{
  CHECK_FALSE(run(vm, "let zero = 0;\nprint(1 / zero);"));
  CHECK(problems.size() == 1);
  CHECK(problems[0].kind == JZ_REPORT_RUN);
  CHECK(problems[0].file == "test.jz");
  CHECK(problems[0].line == 2);
  CHECK(problems[0].column == 0);
  CHECK(problems[0].function == "<main>");
  CHECK(problems[0].message == "Division by zero");
  CHECK(reported() == "Runtime error at line 2 of test.jz in `<main>`: Division by zero\n");
}

TEST_CASE_FIXTURE(reporting_machine, "a wrong call of the host is reported without a line")
{
  jz::script script = vm.load("game.jz", game);
  auto divide = script.find<int32_t(jz::value, int32_t)>("divide");
  CHECK_FALSE(divide(*script.make("text"), 1));
  CHECK(reported() == "Runtime error: Argument 1 of `divide` must be int\n");
  jz_value arg = jz_int(1);
  CHECK_FALSE(jz_call(divide.get().get(), &arg, 1, nullptr));
  CHECK(reported() == "Runtime error: `divide` takes 2 arguments, not 1\n");
}

TEST_CASE_FIXTURE(reporting_machine, "a call without an end is reported")
{
  CHECK_FALSE(vm.load("game.jz", game).find<int32_t(int32_t)>("nest")(1));
  CHECK(reported() == "Runtime error at line 13 of game.jz in `nest`: Stack overflow\n");
}

TEST_CASE_FIXTURE(reporting_machine, "looking for a missing function isn't a problem")
{
  CHECK_FALSE(vm.load("game.jz", game).find<void()>("missing"));
  CHECK(problems.empty());
}

struct failing_machine : reporting_machine
{
  jz::script game_script = vm.load("game.jz", game);
  jz::function<int32_t(int32_t, int32_t)> divide =
    game_script.find<int32_t(int32_t, int32_t)>("divide");
  const std::string division =
    "Runtime error at line 12 of game.jz in `divide`: Division by zero\n";
  const std::string explanation = "Runtime error at line 1 of test.jz in `<main>`: No number\n";
};

TEST_CASE_FIXTURE(failing_machine, "a function can go on after a failed call")
{
  vm.bind("goOn", [&] { divide(1, 0); });
  CHECK(run(vm, "external goOn(); goOn(); goOn();"));
  CHECK(reported() == division + division);
}

TEST_CASE_FIXTURE(failing_machine, "a function can explain a failed call")
{
  vm.bind("explain", [&]() -> jz::result<int32_t> {
    divide(1, 0);
    return jz::error("No number");
  });
  CHECK_FALSE(run(vm, "external explain() -> int; explain();"));
  CHECK(reported() == division + explanation);
}

TEST_CASE_FIXTURE(failing_machine, "a call with a wrong argument is reported once")
{
  auto any = game_script.find<int32_t(jz::value, int32_t)>("divide");
  vm.bind("goOn", [&] { any(*game_script.make("text"), 0); });
  vm.bind("explain", [&]() -> jz::result<int32_t> {
    any(*game_script.make("text"), 0);
    return jz::error("No number");
  });
  const std::string type = "Runtime error: Argument 1 of `divide` must be int\n";
  CHECK(run(vm, "external goOn(); goOn();"));
  CHECK(reported() == type);
  CHECK_FALSE(run(vm, "external explain() -> int; explain();"));
  CHECK(reported() == type + explanation);
}

TEST_CASE_FIXTURE(failing_machine, "a value that can't be made is reported where the script is")
{
  vm.bind("make", [&](const jz::script& own) { return own.make(counter{1}).has_value(); });
  CHECK(run(vm, "external make() -> bool;\nlet made = make();\nlet next = 1;"));
  CHECK(problems.size() == 1);
  CHECK(problems[0].line == 2);
  CHECK(problems[0].function == "<main>");
}

TEST_CASE_FIXTURE(failing_machine, "a later problem isn't mistaken for the one before")
{
  vm.bind("goOn", [&] { divide(1, 0); });
  CHECK_FALSE(run(vm, "external goOn(); goOn(); let zero = 0; print(1 / zero);"));
  CHECK(reported()
        == division + "Runtime error at line 1 of test.jz in `<main>`: Division by zero\n");
}

TEST_CASE_FIXTURE(reporting_machine, "the types of a function are checked before the script runs")
{
  int calls = 0;
  vm.bind("add", [&](int32_t a, int32_t) { return ++calls + a; });
  CHECK_FALSE(vm.load("game.jz", "add(1.0, 2);\nexternal add(a: float, b: int) -> int;"));
  CHECK(calls == 0);
  CHECK(reported()
        == "Error at game.jz:2:10: `add` is (float, int) -> int in the script, "
           "but (int, int) -> int in the host\n");
}

TEST_CASE_FIXTURE(reporting_machine, "a generic function is checked once for each type")
{
  vm.bind("show", [](std::optional<int32_t>) {});
  CHECK_FALSE(vm.load("game.jz", R"(external show<T>(value: T);
    show(1); show(null); show(cast::<?int>(1)); show("a"); show([1]);)"));
  CHECK(problems.size() == 2);
}

TEST_CASE_FIXTURE(reporting_machine, "the types of a function are checked when the host finds it")
{
  jz::script script = vm.load("game.jz", game);
  CHECK(script.find<jz::value(jz::value, jz::value)>("divide"));
  CHECK(problems.empty());
  CHECK_FALSE(script.find<int32_t(int32_t, float)>("divide"));
  CHECK(reported()
        == "Error at game.jz:12:3: `divide` is (int, int) -> int in the script, "
           "but (int, float) -> int in the host\n");
}

struct declaring_machine : reporting_machine
{
  bool
  declared(const std::string& type)
  {
    const std::string types = R"(
      struct Vec2 { x: float = 0.0, y: float = 0.0 }
      enum State { Idle, Running }
      external struct Texture;
      external struct Texture2;
    )";
    bool ok = static_cast<bool>(vm.load("game.jz", types + "external f" + type + ";"));
    CHECK(problems.size() == (ok ? 0 : 1));
    problems.clear();
    return ok;
  }
};

TEST_CASE_FIXTURE(declaring_machine, "simple types of C++ have to match")
{
  vm.bind("f", [](bool, uint8_t, int64_t, double, std::string_view, const std::string&) {});
  CHECK(declared("(a: bool, b: int, c: int, d: float, e: string, f: string)"));
  CHECK_FALSE(declared("(a: bool, b: int, c: int, d: float, e: string)"));
  CHECK_FALSE(declared("(a: bool, b: int, c: int, d: float, e: string, f: string) -> int"));
}

TEST_CASE_FIXTURE(declaring_machine, "structs, enums, arrays and dictionaries have to match")
{
  vm.bind("f", [](const vec2&, state, std::vector<std::optional<vec2>>,
                  std::unordered_map<std::string, int32_t>) {});
  CHECK(declared("(a: Vec2, b: State, c: [?Vec2], d: [string: int])"));
  CHECK(declared("(a: Vec2, b: State, c: [Vec2], d: [string: int])"));
  CHECK_FALSE(declared("(a: ?Vec2, b: State, c: [Vec2], d: [string: int])"));
  CHECK_FALSE(declared("(a: Vec2, b: Vec2, c: [Vec2], d: [string: int])"));
  CHECK_FALSE(declared("(a: Vec2, b: State, c: [Vec2], d: [int: int])"));
}

TEST_CASE_FIXTURE(declaring_machine, "a reference can't be null, but a pointer can")
{
  vm.bind("f", [](texture&, texture*, std::shared_ptr<texture>) {});
  CHECK(declared("(a: Texture, b: Texture, c: Texture)"));
  CHECK(declared("(a: Texture, b: ?Texture, c: ?Texture)"));
  CHECK_FALSE(declared("(a: ?Texture, b: Texture, c: Texture)"));
  CHECK_FALSE(declared("(a: Texture, b: Texture2, c: Texture)"));
}

TEST_CASE_FIXTURE(declaring_machine, "a pointer can be returned")
{
  vm.bind("f", []() -> texture* { return nullptr; });
  CHECK(declared("() -> ?Texture"));
  CHECK(declared("() -> Texture"));
  CHECK_FALSE(declared("()"));
  CHECK_FALSE(declared("() -> [Texture]"));
}

TEST_CASE_FIXTURE(declaring_machine, "an optional can't be returned as a value")
{
  vm.bind("f", []() -> std::optional<int32_t> { return 1; });
  CHECK(declared("() -> ?int"));
  CHECK_FALSE(declared("() -> int"));
}

TEST_CASE_FIXTURE(declaring_machine, "a `jz::result` has the type of its value")
{
  vm.bind("f", []() -> jz::result<int32_t> { return 1; });
  CHECK(declared("() -> ?int"));
  CHECK(declared("() -> int"));
  vm.bind("f", []() -> jz::result<void> { return {}; });
  CHECK(declared("()"));
  CHECK_FALSE(declared("() -> int"));
}

TEST_CASE_FIXTURE(declaring_machine, "a `jz::value` has any type")
{
  vm.bind("f", [](jz::value, std::vector<jz::value>) { return jz::value(); });
  CHECK(declared("(a: ?Vec2, b: [State]) -> string"));
  CHECK(declared("(a: () -> int, b: [[int]])"));
  CHECK_FALSE(declared("(a: int, b: int)"));
}

TEST_CASE_FIXTURE(declaring_machine, "a `jz::function` has to match")
{
  vm.bind("f", [](jz::function<std::optional<int32_t>(texture*)>) {});
  CHECK(declared("(a: (Texture) -> int)"));
  CHECK(declared("(a: (?Texture) -> ?int)"));
  CHECK_FALSE(declared("(a: (Texture) -> string)"));
  CHECK_FALSE(declared("(a: (Texture, int) -> int)"));
  CHECK_FALSE(declared("(a: () -> int)"));
}

TEST_CASE_FIXTURE(declaring_machine, "a converter of the host says its type itself")
{
  vm.bind("f", [](celsius, std::vector<celsius>) {});
  CHECK(declared("(a: float, b: [float])"));
  CHECK_FALSE(declared("(a: float, b: [int])"));
}

TEST_CASE_FIXTURE(declaring_machine, "a `jz::script` isn't a parameter of the script")
{
  vm.bind("f", [](const jz::script&, int32_t) {});
  CHECK(declared("(a: int)"));
}

TEST_CASE_FIXTURE(declaring_machine, "a method has to match")
{
  vm.bind("Texture.width", &texture::width);
  const std::string script = "external struct Texture; struct Texture impl { external width() -> ";
  CHECK(vm.load("game.jz", script + "int; }"));
  CHECK_FALSE(vm.load("game.jz", script + "float; }"));
}

TEST_CASE_FIXTURE(reporting_machine, "a guard stops every kind of endless script")
{
  const std::string functions = R"(
    struct Node { next: ?Node }
    struct Point { x: int, y: int }
    enum Event { Hit(amount: int), Died }
    again(n: int) -> int { return again(n + 1); }
    deeper(n: int) -> int { if n > 100 { return 0; } return deeper(n + 1) + deeper(n + 1); }
    ping(f: (int) -> int, n: int) -> int { return f(n); }
    pong(n: int) -> int { return ping(pong, n + 1); }
    slow(n: int) -> bool { return n < 0; }
    moved(p: Point) -> Point { return moved(Point { x: p.y, y: p.x }); }
  )";
  const std::string endless[] = {
    "while true {}",
    "while true { continue; }",
    "let i = 0; while i < 1 { i = i * 2; }",
    "let i = 0; while i <= 0 { i = i * 2; }",
    "let i = 0; while i == 0 { i = i * 2; }",
    "let i = 0; while i != 1 { i = i * 2; }",
    "let i = 0; while 1 > i { i = i * 2; }",
    "let i = 0; let j = 1; while i < j { i = i * 2; }",
    "let i = 0; let j = 1; while i != j { i = i * 2; }",
    "let x = 0.0; while x < 1.0 { x = x * 2.0; }",
    "let x = 0.0; while x != 1.0 { x = x * 2.0; }",
    "let s = \"a\"; while s == \"a\" { s = s + \"\"; }",
    "let on = true; while on { on = !!on; }",
    "let off = false; while !off { off = off && true; }",
    "let i = 0; while i < 1 || i > 5 { i = i * 2; }",
    "let i = 0; while i < 1 && i > -5 { i = i * 2; }",
    "let n: ?Node = Node { next: null }; while n != null { n = Node { next: n }.next; }",
    "let n: ?Node = null; while n == null { n = Node { next: null }.next; }",
    "let e = Event.Died; while e == Event.Died { e = Event.Died; }",
    "let i = 0; while true { i = i + 1; if i % 2 == 0 { continue; } i.toString(); }",
    "for i in range(0, 1000000) {}",
    "for i in range(0, 1000000) { if i > 5 { continue; } let text = i.toString(); }",
    "for i in many {}",
    "for i in many { let text = i.toString(); }",
    "while true { for i in [1, 2, 3] {} }",
    "while true { for s in [\"a\", \"b\"] { continue; } }",
    "again(0);",
    "deeper(0);",
    "pong(0);",
    "moved(Point { x: 1, y: 2 });",
    "many.map((i: int) => i + 1);",
    "many.map((i: int) => i.toString());",
    "many.any((i: int) => i < 0);",
    "many.reduce(0, (a: int, b: int) => a + b);",
    "range(0, 1000000).all((i: int) => i >= 0);",
    "many.any(slow);",
    "many.find(slow);",
    "many.filter(slow);",
    "let twice = (i: int) => i * 2; many.map(twice);",
    "let n = 2; let times = (i: int) => i * n; many.map(times);",
  };

  for (const std::string& code : endless) {
    CAPTURE(code);
    jz::script script =
      vm.load("game.jz", functions + "main() { let many = range(0, 1000000); " + code + " }");
    if (!script) {
      FAIL_CHECK(reported());
      continue;
    }
    problems.clear();

    int asked = 0;
    CHECK(vm.set_guard(1000, [&] { return ++asked < 3; }));
    CHECK_FALSE(script.find<void()>("main")());
    CHECK(asked == 3);
    CHECK(problems.size() == 1);
    CHECK(reported().find("The host stopped the script") != std::string::npos);
  }
}

struct guarded_machine : reporting_machine
{
  int asked = 0;
  jz::script script;
  jz::function<int32_t(int32_t)> count;

  guarded_machine()
  {
    vm.bind("back", [](const jz::script& running) { return running.find<void()>("spin")(); });
    script = vm.load("game.jz", R"(external back() -> bool;
      count(n: int) -> int { let sum = 0; for i in range(0, n) { sum = sum + i; } return sum; }
      spin() {
        while true {}
      }
      nested() -> bool { let ok = back(); count(50); return ok; }
      calls() { count(1); count(1); count(1); })");
    count = script.find<int32_t(int32_t)>("count");
  }

  void
  stop_after(uint32_t steps)
  {
    CHECK(vm.set_guard(steps, [this] { ++asked; return false; }));
  }
};

TEST_CASE_FIXTURE(guarded_machine, "each call has its own steps")
{
  stop_after(100);
  for (int i = 0; i < 10; ++i) {
    CHECK(count(90) == 4005);
  }
  CHECK(asked == 0);
}

TEST_CASE_FIXTURE(guarded_machine, "a stopped call is reported with its line")
{
  stop_after(100);
  CHECK_FALSE(count(200));
  CHECK(asked == 1);
  CHECK(reported()
        == "Runtime error at line 2 of game.jz in `count`: The host stopped the script\n");
  CHECK_FALSE(script.find<void()>("spin")());
  CHECK(reported()
        == "Runtime error at line 4 of game.jz in `spin`: The host stopped the script\n");
}

TEST_CASE_FIXTURE(guarded_machine, "only the inner call stops, and the outer one goes on")
{
  stop_after(100);
  CHECK(script.find<bool()>("nested")() == false);
  CHECK(asked == 1);
  CHECK(problems.size() == 1);
}

TEST_CASE_FIXTURE(guarded_machine, "a call is a step")
{
  CHECK(vm.set_guard(0, [&] { return ++asked < 5; }));
  CHECK(script.find<void()>("calls")());
  CHECK(asked == 3);
}

TEST_CASE_FIXTURE(guarded_machine, "a guard is released when it is removed")
{
  auto owned = std::make_shared<int>(0);
  CHECK(vm.set_guard(1, [owned] { return false; }));
  CHECK_FALSE(count(5));
  CHECK(owned.use_count() == 2);
  jz_vm_set_guard(vm.get(), 0, nullptr, nullptr, nullptr);
  CHECK(owned.use_count() == 1);
  CHECK(count(1000));
}

TEST_CASE_FIXTURE(guarded_machine, "a guard can't call the script that it looks at")
{
  bool could_call = true;
  CHECK(vm.set_guard(50, [&] { could_call = count(1).has_value(); return false; }));
  CHECK_FALSE(count(60));
  CHECK_FALSE(could_call);
  CHECK(reported()
        == "Runtime error: A guard can't call scripts\n"
           "Runtime error at line 2 of game.jz in `count`: The host stopped the script\n");
}

TEST_CASE_FIXTURE(machine, "a reporter can't call scripts")
{
  jz::script script = vm.load("game.jz", game);
  auto divide = script.find<int32_t(int32_t, int32_t)>("divide");
  int count = 0;
  vm.set_reporter([&](const jz_report& report) {
    ++count;
    std::string message = report.message;
    CHECK_FALSE(divide(4, 2));
    CHECK_FALSE(script.run());
    CHECK(message == report.message);
  });
  vm.bind("tryDivide", [&] { return divide(1, 0).has_value(); });

  CHECK(run(vm, R"(
    external tryDivide() -> bool;
    let names = ["a" + "b"];
    let all = names.map((name: string) => name + tryDivide().toString());
    if all[0] != "abfalse" { let zero = 0; print(1 / zero); }
  )"));
  CHECK(count == 1);
  CHECK(divide(4, 2) == 2);
}

TEST_CASE("a reporter is released when nothing needs it")
{
  auto state = std::make_shared<int>(0);
  {
    jz::vm vm;
    vm.set_reporter([state](const jz_report&) { ++*state; });
    CHECK_FALSE(vm.load("a.jz", "a;"));
    CHECK(state.use_count() == 2);

    auto next = std::make_shared<int>(0);
    vm.set_reporter([next](const jz_report&) { ++*next; });
    CHECK(state.use_count() == 1);
    CHECK_FALSE(vm.load("a.jz", "a;"));
    CHECK(*state == 1);
    CHECK(*next == 1);

    vm.set_reporter([state](const jz_report&) {});
    CHECK(next.use_count() == 1);
  }
  CHECK(state.use_count() == 1);
}

struct caller
{
  const jz::function<int32_t(int32_t, int32_t)>& divide;
  int& failures;

  ~caller() { failures += !divide(4, 2); }
};

template <>
inline constexpr auto jz::type_of<caller> = jz::as_handle("Caller");

TEST_CASE_FIXTURE(machine, "a script can't be called to release an object")
{
  jz::script script = vm.load("game.jz", game);
  auto divide = script.find<int32_t(int32_t, int32_t)>("divide");
  int failures = 0;
  vm.bind("create", [&] { return std::unique_ptr<caller>(new caller{divide, failures}); });
  CHECK(exec(R"(
    external struct Caller;
    external create() -> Caller;
    drop(n: int) -> int { let caller = create(); let sum = n + 1; return sum; }
    expect([1, 2].map((n: int) => drop(n) * 10)[1] == 30);
  )"));
  CHECK(failures == 2);
  CHECK(divide(4, 2) == 2);
}

TEST_CASE("a machine can be moved with its functions and its loader")
{
  jz::vm old;
  old.bind("add", add);
  old.set_loader([](std::string_view) { return "export one() -> int { return 1; }"s; });
  jz::vm vm = std::move(old);
  CHECK(run(vm, "import game; external add(a: int, b: int) -> int; add(one(), 2);"));
}

TEST_CASE("nothing works with a machine that moved away")
{
  jz::vm old;
  jz::vm vm = std::move(old);
  CHECK_FALSE(old);
  CHECK_FALSE(run(old, ""));
  CHECK_FALSE(old.bind("add", add));
  CHECK_FALSE(old.set_loader([](std::string_view) { return std::nullopt; }));
}
