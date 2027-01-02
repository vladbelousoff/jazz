#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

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

/* Has a converter of its own */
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

/* All types of a generic enum have the same name */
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
  CHECK(exec(half + "expect([2, 4].map(half) == [1, 2]);"));
  CHECK_FALSE(exec(half + "[2, 3].map(half);"));
  CHECK_FALSE(exec(half + "[2, 3].any((n: int) => half(n) == 0);"));
  CHECK_FALSE(exec(half + R"(["a" + "b"].map((text: string) => half(text.length() + 1));)"));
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

TEST_CASE_FIXTURE(machine, "dictionaries are converted")
{
  using ages = std::unordered_map<std::string, int32_t>;
  ages seen;
  vm.bind("older", [&](const ages& people) {
    seen = people;
    ages result = people;
    for (auto& [name, age] : result) {
      ++age;
    }
    return result;
  });
  vm.bind("count", [](std::unordered_map<std::string_view, jz::value> any) {
    return any.size();
  });
  vm.bind("flip", [](std::unordered_map<bool, state> states) {
    std::unordered_map<state, bool> result;
    for (auto [key, item] : states) {
      result[item] = key;
    }
    return result;
  });
  vm.bind("nested", [](std::unordered_map<int32_t, std::vector<ages>> all) { return all; });

  CHECK(exec(R"(
    enum State { Idle, Running }
    external older(people: [string: int]) -> [string: int];
    external count<T>(items: [string: T]) -> int;
    external flip(states: [bool: State]) -> [State: bool];
    external nested(groups: [int: [[string: int]]]) -> [int: [[string: int]]];
    let people = ["Ada": 36, "Bob": 20];
    expect(older(people) == ["Bob": 21, "Ada": 37]);
    expect(people == ["Ada": 36, "Bob": 20]);
    expect(count(["a": 1.5, "b": 2.5]) == 2);
    expect(count::<int>([:]) == 0);
    expect(flip([true: State.Idle, false: State.Running])
           == [State.Idle: true, State.Running: false]);
    expect(nested([1: [["a": 1], [:]], 2: []]) == [1: [["a": 1], [:]], 2: []]);
  )"));
  CHECK(seen == ages{{"Ada", 36}, {"Bob", 20}});

  CHECK(exec(R"(
    external older(people: [string: int]) -> [string: int];
    expect(older([:]) == [:]);
  )"));
  CHECK(seen.empty());
}

TEST_CASE_FIXTURE(machine, "a dictionary that doesn't fit is reported")
{
  vm.bind("read", [](std::unordered_map<uint8_t, int32_t>) {});
  vm.bind("readItems", [](std::vector<int32_t>) {});
  CHECK(exec("external read(items: [int: int]); read([255: 1]);"));
  CHECK_FALSE(exec("external read(items: [int: int]); read([256: 1]);"));
  CHECK_FALSE(exec("external read(items: [string: int]); read([\"a\": 1]);"));
  CHECK_FALSE(exec("external read(items: [int]); read([]);"));
  CHECK_FALSE(exec("external readItems(items: [int: int]); readItems([:]);"));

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
  vm.bind("typeName", [](const jz::script& script) {
    return std::string(script.type_arg(0)->text);
  });
  vm.bind("isInt", [](const jz::script& script) {
    return script.type_arg(0)->id == "int" && !script.type_arg(1);
  });
  vm.bind("Player.typeName", [](const jz::script& script, const jz::value&) {
    return std::string(script.type_arg(0)->text);
  });

  CHECK(exec(R"(
    struct Player { hp: int = 100 }
    struct Player impl { external typeName<T>() -> string; }
    external typeName<T>() -> string;
    external isInt<T>() -> bool;
    arrayName<T>(value: T) -> string { return typeName::<[T]>(); }
    expect(typeName::<[?Player]>() == "[?Player]");
    expect(Player {}.typeName::<float>() == "float");
    expect(arrayName(true) == "[bool]");
    expect(isInt::<int>());
  )"));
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

TEST_CASE_FIXTURE(machine, "structs can be behind a shared_ptr")
{
  auto origin = std::make_shared<vec2>(vec2{1, 2});
  std::shared_ptr<const vec2> kept;
  vm.bind("origin", [&] { return origin; });
  vm.bind("readOnly", [&]() -> std::shared_ptr<const vec2> { return origin; });
  vm.bind("keep", [&](std::shared_ptr<const vec2> any) { kept = std::move(any); });

  const std::string script = R"(
    struct Vec2 { x: float, y: float }
    external origin() -> Vec2;
    external readOnly() -> ?Vec2;
    external keep(point: ?Vec2);
  )";
  CHECK(exec(script + R"(
    expect(origin() == Vec2 { x: 1.0, y: 2.0 });
    expect(readOnly() == origin());
    keep(Vec2 { ..origin(), x: 5.0 });
  )"));

  /* The script got copies, and what the host keeps outlives the script */
  CHECK(origin.use_count() == 1);
  CHECK(origin->x == 1);
  CHECK((kept && kept->x == 5));

  origin = nullptr;
  CHECK(exec(script + "expect(readOnly() == null); keep(null);"));
  CHECK_FALSE(kept);
  CHECK_FALSE(exec(script + "origin();"));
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

TEST_CASE_FIXTURE(machine, "enum classes work everywhere")
{
  using side = door::side;
  jz::function<side(side)> turn;
  jz::value any;
  vm.bind("flip", [](const door& from) {
    door out = from;
    out.hinge = from.hinge == side::left ? side::right : side::left;
    out.locks.push_back(from.handle.value_or(side::right));
    out.handle.reset();
    return out;
  });
  vm.bind("setTurn", [&](jz::function<side(side)> callback) { turn = std::move(callback); });
  vm.bind("farthest", []() -> jz::result<planet> { return planet::earth; });
  vm.bind("next", [](old_style) { return old_second; });
  vm.bind("count", [](const std::vector<std::pair<side, planet>>& pairs) {
    return pairs.size() == 2 && pairs[0] == std::pair(side::right, planet::mars);
  });
  vm.bind("keep", [&](jz::value value) { any = std::move(value); });
  vm.bind("expect", [](bool ok) { CHECK(ok); });

  jz::script script = vm.load("test.jz", R"(
    enum Side { Left, Right }
    enum Planet { Mars, Earth }
    enum Old { First, Second }
    struct Door { hinge: Side, locks: [Side], handle: ?Side }
    external expect(ok: bool);
    external flip(door: Door) -> Door;
    external setTurn(callback: (Side) -> Side);
    external farthest() -> Planet;
    external next(old: Old) -> Old;
    external count(pairs: [Side: Planet]) -> bool;
    external keep<T>(value: T);

    other(side: Side) -> Side {
      return match side { Left => Side.Right, Right => Side.Left };
    }
    find(sides: [Side], wanted: ?Side) -> ?Side {
      return sides.find((side: Side) => side == wanted);
    }

    let flipped = flip(Door { hinge: Side.Left, locks: [Side.Left], handle: Side.Left });
    expect(flipped == Door { hinge: Side.Right, locks: [Side.Left, Side.Left], handle: null });
    expect(farthest() == Planet.Earth);
    expect(next(Old.First) == Old.Second);
    expect(count([Side.Right: Planet.Mars, Side.Left: Planet.Earth]));
    setTurn(other);
    keep(flipped);
  )");
  CHECK(script.run());
  if (!turn) {
    return;
  }

  CHECK(turn(side::left) == side::right);
  CHECK(script.find<side(side)>("other")(side::right) == side::left);
  auto find = script.find<std::optional<side>(std::vector<side>, std::optional<side>)>("find");
  CHECK(*find({side::left, side::right}, side::right) == side::right);
  CHECK_FALSE(*find({side::left}, side::right));
  CHECK_FALSE(script.find<planet(planet)>("other"));

  CHECK(any.field<side>("hinge") == side::right);
  CHECK(any.field("locks")->item<side>(0) == side::left);
  CHECK_FALSE(any.field<planet>("hinge"));
  CHECK(script.make(side::right)->member("Side") == jz::id("Right"));
  CHECK(script.make(planet::mars)->as<planet>() == planet::mars);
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

  jz::value null;
  CHECK(null.kind() == JZ_KIND_NULL);
  CHECK_FALSE(null.type());
  CHECK_FALSE(null.member());
  CHECK_FALSE(null.field_at(0));
  CHECK_FALSE(null.entry_at(0));
  CHECK_FALSE(null.entry(1));
}

TEST_CASE_FIXTURE(machine, "dictionaries are searched by key")
{
  jz::value dict;
  vm.bind("keep", [&](jz::value any) { dict = std::move(any); });
  const std::string script = "enum State { Idle, Running } enum Other { Idle } "
                             "external keep<T>(value: T); ";
  CHECK(exec(script + R"(keep(["a": 1, "b": 2]);)"));
  CHECK(dict.size() == 2);
  CHECK(dict.entry<int32_t>("b") == 2);
  CHECK(dict.entry<int32_t>(std::string("a")) == 1);
  CHECK(dict.entry("a")->as<int32_t>() == 1);
  CHECK_FALSE(dict.entry("c"));
  CHECK_FALSE(dict.entry(1));
  CHECK_FALSE(dict.entry<std::string>("a"));
  CHECK(dict.entry<int32_t>(dict.entry_at(1)->first) == 2);
  CHECK_FALSE(dict.item(0));

  CHECK(exec(script + "keep([3: [1], 4: []]);"));
  CHECK(dict.entry(3)->size() == 1);
  CHECK_FALSE(dict.entry("3"));
  CHECK(exec(script + "keep([State.Running: 5]);"));
  CHECK(dict.entry<int32_t>(state::running) == 5);
  CHECK_FALSE(dict.entry(state::idle));
  CHECK(exec(script + "keep(cast::<[string: int]>([:]));"));
  CHECK(dict.size() == 0);
  CHECK_FALSE(dict.entry("a"));
}

TEST_CASE_FIXTURE(machine, "pairs keep the order of a dictionary")
{
  using entries = std::vector<std::pair<std::string, int32_t>>;
  entries seen;
  vm.bind("turn", [&](entries pairs) {
    seen = pairs;
    std::reverse(pairs.begin(), pairs.end());
    return pairs;
  });
  const std::string script =
    "external turn(pairs: [string: int]) -> [string: int];";
  CHECK(exec(script + R"(
    expect(turn(["z": 1, "a": 2, "m": 3]).toString() == "{\"m\":3,\"a\":2,\"z\":1}");
  )"));
  CHECK(seen == entries{{"z", 1}, {"a", 2}, {"m", 3}});
  CHECK_FALSE(vm.load("test.jz", "external turn(pairs: [int]) -> [string: int];"));

  /* An empty array isn't an empty dictionary */
  jz::value any;
  vm.bind("keep", [&](jz::value value) { any = std::move(value); });
  CHECK(exec("external keep<T>(value: T); keep(cast::<[int]>([]));"));
  CHECK(any.as<std::vector<int32_t>>());
  CHECK_FALSE(any.as<entries>());
  CHECK_FALSE(any.as<std::unordered_map<std::string, int32_t>>());
  CHECK(exec("external keep<T>(value: T); keep(cast::<[string: int]>([:]));"));
  CHECK(any.as<entries>());
  CHECK_FALSE(any.as<std::vector<int32_t>>());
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

  /* Also inside of other types */
  vm.bind("loadAll", [] {
    std::unordered_map<std::string, std::vector<std::unique_ptr<texture>>> all;
    all["images"].push_back(std::make_unique<texture>("a.png"));
    all["images"].push_back(std::make_unique<texture>("b.png"));
    return all;
  });
  CHECK(exec(R"(
    external struct Texture;
    struct Texture impl { external path() -> string; }
    external loadAll() -> [string: [Texture]];
    expect(loadAll()["images"] != null);
  )"));
  CHECK(texture::live == 0);

  /* Nothing leaks when the script can't take it */
  CHECK_FALSE(exec(R"(external load(path: string) -> int; load("a.png");)"));
  CHECK(texture::live == 0);
}

TEST_CASE_FIXTURE(machine, "a script shares the handles that it gets as shared_ptr")
{
  std::shared_ptr<texture> cached = std::make_shared<texture>("a.png");
  std::shared_ptr<const texture> kept;
  vm.bind("load", [&] { return cached; });
  vm.bind("create", [] { return std::make_shared<texture>("b.png"); });
  vm.bind("unique", [] { return std::make_unique<texture>("c.png"); });
  vm.bind("none", [] { return std::shared_ptr<texture>(); });
  vm.bind("same", [](std::shared_ptr<texture> image) { return image; });
  vm.bind("keep", [&](const std::shared_ptr<const texture>& image) { kept = image; });
  vm.bind("owners", [](const std::shared_ptr<texture>& image) { return image.use_count(); });
  vm.bind("Texture.path", &texture::path);

  const std::string script = R"(
    external struct Texture;
    struct Texture impl { external path() -> string; }
    external load() -> Texture;
    external create() -> Texture;
    external unique() -> Texture;
    external none() -> ?Texture;
    external same(image: ?Texture) -> ?Texture;
    external keep(image: ?Texture);
    external owners(image: Texture) -> int;
  )";
  CHECK(exec(script + R"(
    let image = load();
    expect(image.path() == "a.png");
    expect(same(image) == image && load() == image);
    expect(none() == null && same(null) == null);
    expect(owners(image) == 3); // The host, the script and the argument
    keep(create());
  )"));
  CHECK(cached.use_count() == 1);

  /* The host still has it after the script ends */
  CHECK((kept && kept->path() == "b.png"));
  CHECK(kept.use_count() == 1);
  CHECK(exec(script + "keep(null);"));
  CHECK_FALSE(kept);

  /* There is nothing to share when the script is the only owner */
  CHECK(exec(script + "unique();"));
  CHECK_FALSE(exec(script + "keep(unique());"));

  /* Nothing leaks when the script can't take it */
  CHECK_FALSE(exec("external load() -> int; load();"));
  CHECK_FALSE(exec("external struct Texture; external load() -> int; load();"));
  CHECK(cached.use_count() == 1);
  cached = nullptr;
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

TEST_CASE_FIXTURE(machine, "generic enums go in and out")
{
  const std::string declarations = R"(
    enum Option<T> { None, Some(value: T) }
    external half(from: Option<int>) -> Option<int>;
    external name(from: Option<[string]>) -> Option<?string>;
    external wrong() -> Option<int>;
  )";
  vm.bind("half", [](option<int> from) -> option<int> {
    const found<int>* number = std::get_if<found<int>>(&from);
    return number ? option<int>(found<int>{number->value / 2}) : from;
  });
  vm.bind("name", [](const option<std::vector<std::string>>& from) -> option<std::string> {
    return found<std::string>{std::get<1>(from).value.at(0)};
  });
  vm.bind("wrong", []() -> option<std::string> { return found<std::string>{"one"}; });

  CHECK(exec(declarations + R"(
    expect(half(Option.Some(4)) == Option.Some(2));
    expect(half(Option.None) == Option.None);
    expect(name(Option.Some(["a"])) == Option.Some("a"));
  )"));
  CHECK_FALSE(exec(declarations + "wrong();"));

  jz::script script = vm.load("test.jz", R"(
    enum Option<T> { None, Some(value: T) }
    twice(from: Option<int>) -> Option<int> {
      return match from { Some(n) => Option.Some(n * 2), None => from };
    }
  )");
  auto twice = script.find<option<int>(option<int>)>("twice");
  std::optional<option<int>> result = twice(found<int>{4});
  CHECK((result && std::get<1>(*result).value == 8));
  auto mistaken = script.find<option<int>(option<std::string>)>("twice");
  CHECK((!mistaken || !mistaken(found<std::string>{"4"})));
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
    CHECK_FALSE(run(vm, "import json; json."s + call + ";"));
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
    CHECK_FALSE(run(vm, "import syntax; syntax."s + call + ";"));
  }

  library = R"(
    package json;
    export enum Result { Ok, Failed }
    export external decode<T>(text: T) -> Result;
  )";
  CHECK_FALSE(run(vm, "import json; json.decode(1);"));
  CHECK_FALSE(run(vm, "import json; json.decode(\"1\");"));

  library = R"(
    package math;
    export trait Number { half() -> int; }
    export external sqrt(x: int) -> float;
    export external pow(x: float) -> float;
    export external max<T>(a: T, b: T) -> T;
    export external min<T>(a: T) -> T;
    export external abs<T>(a: T) -> T;
    half<T: Number>(a: T) -> int { return a.half(); }
  )";
  for (const char* call : {"sqrt(4)", "pow(1.0)", R"(max("a", "b"))", "min(1)", R"(abs("a"))"}) {
    CAPTURE(call);
    CHECK_FALSE(run(vm, "import math; math."s + call + ";"));
  }

  library = R"(
    package fs;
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
    CHECK_FALSE(run(vm, "import fs; fs."s + call + ";"));
  }
}

TEST_CASE_FIXTURE(machine, "only `print`, `input` and `prompt` can be replaced")
{
  std::string printed;
  vm.bind("print", [&](std::string_view text) { printed += text; });
  CHECK(exec(R"(print("a"); print("é");)"));
  CHECK(printed == "aé");

  std::string asked;
  std::optional<std::string> answer = "Ada";
  vm.bind("input", [&] { return std::exchange(answer, std::nullopt); });
  vm.bind("prompt", [&](std::string_view text) {
    asked += text;
    return std::optional("Bob"s);
  });
  CHECK(exec(R"(expect(input() == "Ada"); expect(input() == null); expect(prompt("Name? ") == "Bob");)"));
  CHECK(asked == "Name? ");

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

  /* A copy of the state stays as it is */
  std::optional<jz::value> next = hit(*world, 3);
  CHECK(next);
  next = hit(std::move(*next), 4);
  CHECK(next);
  CHECK(next->field<std::vector<int32_t>>("hits") == std::vector{3, 4});
  CHECK(world->field<std::vector<int32_t>>("hits") == std::vector<int32_t>());
}

TEST_CASE_FIXTURE(machine, "functions are found by their full names")
{
  jz::script script = vm.load("game.jz", game);
  auto next = script.find<counter(counter, int32_t)>("Counter.next");
  CHECK(next);
  CHECK(next(counter{2}, 3)->count == 5);

  for (const char* name : {"missing", "first", "first<int>", "World", "World.time",
                           "World.hits", "closure", "<main>", "print", ""}) {
    CAPTURE(name);
    CHECK_FALSE(script.find<void()>(name));
  }
  CHECK_FALSE(script.find<void()>("missing")());
  CHECK_FALSE(jz::script().find<void()>("start"));

  vm.set_loader([](std::string_view path) {
    return path == "main.jz" ? std::optional("import tools;"s)
         : path == "tools.jz"
           ? std::optional("package tools; twice(n: int) -> int { return n * 2; }"s)
           : std::nullopt;
  });
  script = vm.load("main.jz");
  CHECK(script.find<int32_t(int32_t)>("tools.twice")(4) == 8);
  CHECK_FALSE(vm.load("missing.jz"));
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

TEST_CASE_FIXTURE(machine, "a running function can call scripts")
{
  jz::script script = vm.load("game.jz", game);
  auto divide = script.find<int32_t(int32_t, int32_t)>("divide");
  vm.bind("divide", [&](int32_t a, int32_t b) { return divide(a, b).value_or(-1); });
  vm.bind("mustDivide", [&](int32_t a, int32_t b) -> jz::result<int32_t> {
    if (auto quotient = divide(a, b)) {
      return *quotient;
    }
    return jz::error("The other script failed");
  });

  const std::string externals = R"(
    external divide(a: int, b: int) -> int;
    external mustDivide(a: int, b: int) -> int;
  )";
  CHECK(exec(externals + R"(
    let text = "a" + "b";
    let parts = [1, 0, 2].map((n: int) => [text, "!"].toString() + divide(4, n).toString());
    expect(parts[0] == ["ab", "!"].toString() + "4");
    expect(parts[1] == ["ab", "!"].toString() + "-1");
    expect(parts[2] == ["ab", "!"].toString() + "2");
    expect(text == "ab");
  )"));
  CHECK_FALSE(exec(externals + "[1, 0].map((n: int) => mustDivide(4, n));"));
  CHECK(exec(externals + "expect(mustDivide(4, 2) == 2);"));

  /* Itself, until there are too many calls */
  jz::function<int32_t(int32_t)> again;
  vm.bind("again", [&](int32_t n) { return again(n).value_or(-1); });
  script = vm.load("again.jz", R"(
    external again(n: int) -> int;
    down(n: int) -> int { if n == 0 { return 0; } return 1 + again(n - 1); }
  )");
  again = script.find<int32_t(int32_t)>("down");
  CHECK(again(100) == 100);
  CHECK(again(1000) != 1000);
  CHECK(again(100) == 100);
}

TEST_CASE_FIXTURE(machine, "callbacks don't need a result")
{
  std::vector<jz::function<void(int32_t)>> handlers;
  std::vector<int32_t> seen;
  vm.bind("onHit", [&](jz::function<void(int32_t)> handler) {
    handlers.push_back(std::move(handler));
  });
  vm.bind("see", [&](int32_t amount) { seen.push_back(amount); });
  jz::script script = vm.load("test.jz", R"(
    external onHit(handler: (int));
    external see(amount: int);
    stop(amount: int) { let item = [0][amount]; }
    later(amount: int) -> () { return () => see(amount); }
    onHit((amount: int) => see(amount + 1));
    onHit(see);
    onHit(stop);
  )");
  CHECK(script.run());
  CHECK(handlers.size() == 3);
  for (size_t i = 0; i < handlers.size(); ++i) {
    CHECK(handlers[i](5) == (i < 2));
  }
  CHECK(seen == std::vector<int32_t>{6, 5});

  auto later = script.find<jz::function<void()>(int32_t)>("later");
  CHECK((*later(7))());
  CHECK(seen.back() == 7);
  CHECK_FALSE(vm.load("test.jz", "external onHit(handler: (int) -> int);"));
  CHECK_FALSE(script.find<jz::function<int32_t()>(int32_t)>("later"));
}

TEST_CASE_FIXTURE(machine, "the host keeps functions of a script")
{
  std::vector<jz::function<bool(int32_t)>> handlers;
  int32_t total = 0;
  vm.bind("onHit", [&](jz::function<bool(int32_t)> handler) {
    handlers.push_back(std::move(handler));
  });
  vm.bind("add", [&](int32_t amount) { total += amount; });
  CHECK(exec(R"(
    external onHit(handler: (int) -> bool);
    external add(amount: int);
    let bonus = 10;
    onHit((amount: int) => { add(amount + bonus); return true; });
  )"));
  CHECK(handlers.size() == 1);
  CHECK(handlers[0](5) == true);
  CHECK(total == 15);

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

TEST_CASE_FIXTURE(machine, "the state moves to another version of a script")
{
  jz::script old = vm.load("game.jz", game);
  jz::script script = vm.load("game.jz", game);
  auto next = script.find<jz::value(jz::value, int32_t)>("Counter.next");
  std::optional<jz::value> state = old.make(counter{1});
  CHECK(state);
  CHECK_FALSE(next(*state, 1));

  std::optional<counter> copy = state->as<counter>();
  CHECK(copy);
  state = script.make(*copy);
  CHECK(state);
  CHECK(next(*state, 1)->field<int32_t>("count") == 2);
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

TEST_CASE_FIXTURE(reporting_machine, "mistakes in scripts are reported")
{
  auto load = [&](const char* text) {
    CHECK_FALSE(vm.load("game.jz", text));
    return reported();
  };
  CHECK(load("let a = ;") == "Error at game.jz:1:9: Expected an expression after `=`\n");
  CHECK(load("let a = 1") == "Error at game.jz:1:10: Expected `;` after `1`\n");
  CHECK(load("\n  let a = \"b;") == "Error at game.jz:2:14: Unterminated string\n");
  CHECK(load("// \xff") == "Error at game.jz:1:4: Invalid UTF-8\n");
  CHECK(load("external f();") == "Error at game.jz:1:10: The host has no function `f`\n");
  CHECK(load("package json;")
        == "Error at game.jz:1:9: The package `json` belongs to the library\n");
  CHECK(load("let a: int = \"\";\nb;")
        == "Error at game.jz:1:14: The value of `a` must be int, not string\n"
           "Error at game.jz:2:1: Unknown name `b`\n");

  vm.set_loader([](std::string_view path) {
    return path == "broken.jz" ? std::optional("let = 1;"s) : std::nullopt;
  });
  CHECK(load("import broken;") == "Error at broken.jz:1:5: Expected a name after `let`\n");
  CHECK(load("import gone;")
        == "Error at game.jz:1:8: Can't read the module `gone` from gone.jz\n");
  CHECK_FALSE(vm.load("gone.jz"));
  CHECK(problems.size() == 1);
  CHECK(problems[0].file == "gone.jz");
  CHECK(problems[0].line == 0);
  CHECK(reported() == "Error: Can't read gone.jz\n");

  CHECK_FALSE(vm.load("game.jz", "let a: int = \"\";"));
  CHECK(problems.size() == 1);
  CHECK(problems[0].kind == JZ_REPORT_LOAD);
  CHECK(problems[0].file == "game.jz");
  CHECK(problems[0].line == 1);
  CHECK(problems[0].column == 14);
  CHECK(problems[0].function == "");
  CHECK(problems[0].message == "The value of `a` must be int, not string");
}

TEST_CASE_FIXTURE(reporting_machine, "problems have the functions that led to them")
{
  std::vector<std::string> callers;
  size_t hidden = 0;
  vm.set_reporter([&](const jz_report& report) {
    callers.clear();
    hidden = report.hidden_caller_count;
    for (size_t i = 0; i < report.caller_count; ++i) {
      const jz_caller& caller = report.callers[i];
      callers.push_back(caller.file + ":"s + std::to_string(caller.line) + " " + caller.function);
    }
  });

  jz::script script = vm.load("game.jz",
                              "half(n: int) -> int { return n / (n - n); }\n"
                              "start() {\n"
                              "  [1].map((n: int) => half(n) + 1);\n"
                              "}\n"
                              "again(n: int) -> int { return 1 + again(n); }\n");
  CHECK_FALSE(script.find<void()>("start")());
  CHECK(callers == std::vector<std::string>{"game.jz:3 start"});
  CHECK(hidden == 0);

  CHECK_FALSE(script.find<int(int)>("half")(1));
  CHECK(callers.empty());

  CHECK_FALSE(script.find<int(int)>("again")(1));
  CHECK(callers.size() == 10);
  CHECK(hidden > 1000);

  CHECK_FALSE(vm.load("game.jz", "let a = ;"));
  CHECK(callers.empty());
}

TEST_CASE_FIXTURE(reporting_machine, "scripts can import packages")
{
  const char* text = "import helper; print(helper.help());";
  CHECK_FALSE(vm.load("game.jz", text));
  CHECK(reported()
        == "Error at game.jz:1:8: Can't read the module `helper` from helper.jz\n");

  /* The first directory wins, and one that doesn't exist is fine */
  std::string seen;
  vm.bind("see", [&](std::string name) { seen += name + "\n"; });
  text = "import helper; external see(name: string); see(helper.help());";
  CHECK(vm.add_packages("../tests/packages/nothing"));
  CHECK(vm.add_packages("../tests/packages/option/"));
  CHECK(vm.add_packages("../tests/packages/packages"));
  CHECK(vm.load("game.jz", text).run());
  CHECK(vm.load("game.jz", "import hello; external see(name: string); see(greet(\"Ada\"));").run());
  CHECK(seen == "the option\nHello Ada\n");

  /* The files of the program come first, but not for a package */
  seen.clear();
  vm.set_loader([](std::string_view path) -> std::optional<std::string> {
    if (path == "helper.jz") {
      return "package mine; export help() -> string { return \"the program\"; }"s;
    }
    if (path == "engine.jz") {
      return "package engine; export version() -> int { return 7; }"s;
    }
    return std::nullopt;
  });
  CHECK(vm.load("game.jz", "import helper; import url; external see(name: string); see(help());").run());
  CHECK(vm.load("game.jz", "import tool; external see(name: string); see(tool.version().toString());").run());
  CHECK(seen == "the program\n7\n");

  /* And nobody can replace the library */
  CHECK_FALSE(vm.load("game.jz", "import fs;"));
  CHECK(reported() == "Error at game.jz:1:8: Can't read the module `fs` from fs.jz\n");
}

TEST_CASE_FIXTURE(reporting_machine, "a program decides about the libraries of packages")
{
  vm.add_packages("../tests/native/packages");
  const char* text = "import hello; external see(n: int); see(hello.add(1, 2)); see(hello.double(3));";
  int32_t seen = 0;
  vm.bind("see", [&](int32_t n) { seen = seen * 100 + n; });
  CHECK_FALSE(vm.load("game.jz", text));
  CHECK(problems.size() == 1);
  CHECK(problems[0].message.starts_with("The package `fast` has no library for "));
  CHECK(problems[0].message.ends_with(", and this program can't build it"));

  /* It isn't needed when the program has all functions itself */
  vm.bind("hello.add", [](int32_t a, int32_t b) { return 10 * (a + b); });
  vm.bind("hello.half", [](int32_t n) { return n / 2; });
  vm.bind("fast.twice", [](int32_t n) { return 20 * n; });
  vm.bind("fast.each", [](jz::value items, jz::value) { return items; });
  for (const char* name : {"fast.newCounter", "fast.Counter.next", "fast.swap", "fast.typeName"}) {
    CHECK(jz_vm_register(vm.get(), name, nullptr, [](auto...) { return false; }, nullptr, nullptr));
  }
  problems.clear();
  CHECK(vm.load("game.jz", text).run());
  CHECK(problems.empty());
  CHECK(seen == 3060);
}

TEST_CASE_FIXTURE(reporting_machine, "what fails while a script runs is reported")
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

  jz::script script = vm.load("game.jz", game);
  auto any = script.find<int32_t(jz::value, int32_t)>("divide");
  CHECK_FALSE(any(*script.make("text"), 1));
  CHECK(reported() == "Runtime error: Argument 1 of `divide` must be int\n");
  jz_value arg = jz_int(1);
  CHECK_FALSE(jz_call(any.get().get(), &arg, 1, nullptr));
  CHECK(reported() == "Runtime error: `divide` takes 2 arguments, not 1\n");
  CHECK_FALSE(script.find<int32_t(int32_t)>("nest")(1));
  CHECK(reported() == "Runtime error at line 13 of game.jz in `nest`: Stack overflow\n");

  CHECK_FALSE(script.find<void()>("missing"));
  CHECK(script.find<int32_t(int32_t, int32_t)>("divide")(4, 2) == 2);
  CHECK(problems.empty());
}

TEST_CASE_FIXTURE(reporting_machine, "every problem is reported once")
{
  jz::script script = vm.load("game.jz", game);
  auto divide = script.find<int32_t(int32_t, int32_t)>("divide");
  auto any = script.find<int32_t(jz::value, int32_t)>("divide");
  auto wrong = [&] { any(*script.make("text"), 0); };
  const std::string division = "Runtime error at line 12 of game.jz in `divide`: Division by zero\n";
  const std::string type = "Runtime error: Argument 1 of `divide` must be int\n";

  vm.bind("goOn", [&] { divide(1, 0); });
  vm.bind("explain", [&]() -> jz::result<int32_t> {
    divide(1, 0);
    return jz::error("No number");
  });
  vm.bind("goOnWrong", [&] { wrong(); });
  vm.bind("explainWrong", [&]() -> jz::result<int32_t> {
    wrong();
    return jz::error("No number");
  });
  vm.bind("make", [&](const jz::script& own) { return own.make(counter{1}).has_value(); });

  CHECK(run(vm, "external goOn(); goOn(); goOn();"));
  CHECK(reported() == division + division);
  CHECK_FALSE(run(vm, "external explain() -> int; explain();"));
  CHECK(reported() == division + "Runtime error at line 1 of test.jz in `<main>`: No number\n");
  CHECK(run(vm, "external goOnWrong(); goOnWrong();"));
  CHECK(reported() == type);
  CHECK_FALSE(run(vm, "external explainWrong() -> int; explainWrong();"));
  CHECK(reported() == type + "Runtime error at line 1 of test.jz in `<main>`: No number\n");

  /* The host function went on without an explanation */
  CHECK(run(vm, "external make() -> bool;\nlet made = make();\nlet next = 1;"));
  CHECK(problems.size() == 1);
  CHECK(problems[0].line == 2);
  CHECK(problems[0].function == "<main>");
  problems.clear();

  /* A later problem isn't mistaken for the one before */
  CHECK_FALSE(run(vm, "external goOn(); goOn(); let zero = 0; print(1 / zero);"));
  CHECK(reported()
        == division + "Runtime error at line 1 of test.jz in `<main>`: Division by zero\n");
}

TEST_CASE_FIXTURE(reporting_machine, "types are checked when a script loads")
{
  int calls = 0;
  vm.bind("add", [&](int32_t a, int32_t) { return ++calls + a; });
  const char* text = "add(1.0, 2);\nexternal add(a: float, b: int) -> int;";
  CHECK_FALSE(vm.load("game.jz", text));
  CHECK(calls == 0);
  CHECK(problems.size() == 1);
  CHECK(problems[0].kind == JZ_REPORT_LOAD);
  CHECK(reported()
        == "Error at game.jz:2:10: `add` is (float, int) -> int in the script, "
           "but (int, int) -> int in the host\n");

  /* Once for each type that a generic function is used with */
  vm.bind("show", [](std::optional<int32_t>) {});
  CHECK_FALSE(vm.load("game.jz", R"(external show<T>(value: T);
    show(1); show(null); show(cast::<?int>(1)); show("a"); show([1]);)"));
  CHECK(problems.size() == 2);
  problems.clear();

  jz::script script = vm.load("game.jz", game);
  CHECK_FALSE(script.find<int32_t(int32_t, float)>("divide"));
  CHECK(reported()
        == "Error at game.jz:12:3: `divide` is (int, int) -> int in the script, "
           "but (int, float) -> int in the host\n");
  CHECK(script.find<jz::value(jz::value, jz::value)>("divide"));
  CHECK(problems.empty());
}

TEST_CASE_FIXTURE(reporting_machine, "the types of C++ have to match the script")
{
  const std::string types = R"(
    struct Vec2 { x: float = 0.0, y: float = 0.0 }
    enum State { Idle, Running }
    external struct Texture;
    external struct Texture2;
  )";
  auto declared = [&](const std::string& type) {
    bool ok = static_cast<bool>(vm.load("game.jz", types + "external f" + type + ";"));
    CHECK(problems.size() == (ok ? 0 : 1));
    problems.clear();
    return ok;
  };

  vm.bind("f", [](bool, uint8_t, int64_t, double, std::string_view, const std::string&) {});
  CHECK(declared("(a: bool, b: int, c: int, d: float, e: string, f: string)"));
  CHECK_FALSE(declared("(a: bool, b: int, c: int, d: float, e: string)"));
  CHECK_FALSE(declared("(a: bool, b: int, c: int, d: float, e: string, f: string) -> int"));

  vm.bind("f", [](const vec2&, state, std::vector<std::optional<vec2>>,
                  std::unordered_map<std::string, int32_t>) {});
  CHECK(declared("(a: Vec2, b: State, c: [?Vec2], d: [string: int])"));
  CHECK(declared("(a: Vec2, b: State, c: [Vec2], d: [string: int])"));
  CHECK_FALSE(declared("(a: ?Vec2, b: State, c: [Vec2], d: [string: int])"));
  CHECK_FALSE(declared("(a: Vec2, b: Vec2, c: [Vec2], d: [string: int])"));
  CHECK_FALSE(declared("(a: Vec2, b: State, c: [Vec2], d: [int: int])"));

  /* A reference can't be null, a pointer can */
  vm.bind("f", [](texture&, texture*, std::shared_ptr<texture>) {});
  CHECK(declared("(a: Texture, b: Texture, c: Texture)"));
  CHECK(declared("(a: Texture, b: ?Texture, c: ?Texture)"));
  CHECK_FALSE(declared("(a: ?Texture, b: Texture, c: Texture)"));
  CHECK_FALSE(declared("(a: Texture, b: Texture2, c: Texture)"));

  vm.bind("f", []() -> texture* { return nullptr; });
  CHECK(declared("() -> ?Texture"));
  CHECK(declared("() -> Texture"));
  CHECK_FALSE(declared("()"));
  CHECK_FALSE(declared("() -> [Texture]"));

  vm.bind("f", []() -> std::optional<int32_t> { return 1; });
  CHECK(declared("() -> ?int"));
  CHECK_FALSE(declared("() -> int"));
  vm.bind("f", []() -> jz::result<int32_t> { return 1; });
  CHECK(declared("() -> ?int"));
  CHECK(declared("() -> int"));
  vm.bind("f", []() -> jz::result<void> { return {}; });
  CHECK(declared("()"));
  CHECK_FALSE(declared("() -> int"));

  vm.bind("f", [](jz::value, std::vector<jz::value>) { return jz::value(); });
  CHECK(declared("(a: ?Vec2, b: [State]) -> string"));
  CHECK(declared("(a: () -> int, b: [[int]])"));
  CHECK_FALSE(declared("(a: int, b: int)"));

  vm.bind("f", [](jz::function<std::optional<int32_t>(texture*)>) {});
  CHECK(declared("(a: (Texture) -> int)"));
  CHECK(declared("(a: (?Texture) -> ?int)"));
  CHECK_FALSE(declared("(a: (Texture) -> string)"));
  CHECK_FALSE(declared("(a: (Texture, int) -> int)"));
  CHECK_FALSE(declared("(a: () -> int)"));

  /* A converter of the host says its type itself */
  vm.bind("f", [](celsius, std::vector<celsius>) {});
  CHECK(declared("(a: float, b: [float])"));
  CHECK_FALSE(declared("(a: float, b: [int])"));

  /* With a method, and with the script before the other parameters */
  vm.bind("f", [](const jz::script&, int32_t) {});
  CHECK(declared("(a: int)"));
  vm.bind("Texture.width", &texture::width);
  CHECK(vm.load("game.jz", "external struct Texture; "
                           "struct Texture impl { external width() -> int; }"));
  CHECK_FALSE(vm.load("game.jz", "external struct Texture; "
                                 "struct Texture impl { external width() -> float; }"));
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

TEST_CASE_FIXTURE(reporting_machine, "a guard counts the steps of each call")
{
  int asked = 0;
  const char* text = R"(external back() -> bool;
    count(n: int) -> int { let sum = 0; for i in range(0, n) { sum = sum + i; } return sum; }
    spin() {
      while true {}
    }
    nested() -> bool { let ok = back(); count(50); return ok; }
    calls() { count(1); count(1); count(1); })";
  vm.bind("back", [&](const jz::script& running) {
    auto spin = running.find<void()>("spin");
    return spin();
  });
  jz::script script = vm.load("game.jz", text);
  auto count = script.find<int32_t(int32_t)>("count");
  auto spin = script.find<void()>("spin");

  CHECK(vm.set_guard(100, [&] { ++asked; return false; }));
  for (int i = 0; i < 10; ++i) {
    CHECK(count(90) == 4005);
  }
  CHECK(asked == 0);
  CHECK_FALSE(count(200));
  CHECK(asked == 1);
  CHECK(reported()
        == "Runtime error at line 2 of game.jz in `count`: The host stopped the script\n");
  CHECK_FALSE(spin());
  CHECK(reported()
        == "Runtime error at line 4 of game.jz in `spin`: The host stopped the script\n");

  /* Only the inner call stops, and a function of the host can go on */
  asked = 0;
  CHECK(script.find<bool()>("nested")() == false);
  CHECK(asked == 1);
  CHECK(problems.size() == 1);
  problems.clear();

  /* Calls are steps, and the host's limit can be tiny */
  CHECK(vm.set_guard(0, [&] { return ++asked < 5; }));
  asked = 0;
  CHECK(script.find<void()>("calls")());
  CHECK(asked == 3);

  /* Without one, a script isn't asked anymore */
  auto owned = std::make_shared<int>(0);
  CHECK(vm.set_guard(1, [owned] { return false; }));
  CHECK_FALSE(count(5));
  CHECK(owned.use_count() == 2);
  jz_vm_set_guard(vm.get(), 0, nullptr, nullptr, nullptr);
  CHECK(owned.use_count() == 1);
  CHECK(count(1000));
  problems.clear();

  /* The guard can't call the script that it looks at */
  bool could_call = true;
  CHECK(vm.set_guard(50, [&] { could_call = count(1).has_value(); return false; }));
  CHECK_FALSE(count(60));
  CHECK_FALSE(could_call);
  CHECK(problems.size() == 2);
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

/* It runs in the middle of other functions */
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

TEST_CASE("a machine can be moved")
{
  jz::vm old;
  old.bind("add", add);
  old.set_loader([](std::string_view) { return "package game; export one() -> int { return 1; }"s; });

  jz::vm vm = std::move(old);
  CHECK(run(vm, "import game; external add(a: int, b: int) -> int; add(game.one(), 2);"));

  CHECK_FALSE(old);
  CHECK_FALSE(run(old, ""));
  CHECK_FALSE(old.bind("add", add));
  CHECK_FALSE(old.set_loader([](std::string_view) { return std::nullopt; }));
}
