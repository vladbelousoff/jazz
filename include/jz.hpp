/*
 * A C++20 interface for jz.h that converts between the types of both languages:
 *
 *   jz::vm vm;
 *   vm.bind("roll", [](int32_t sides) { return std::rand() % sides; });
 *   jz::script script = vm.load("game.jz");
 *   auto update = script.find<jz::value(jz::value, float)>("update");
 *
 * It needs neither exceptions nor RTTI. Failures are return values, and an
 * exception that leaves a bound function ends the process.
 */
#pragma once

#if defined(_MSVC_LANG) ? _MSVC_LANG < 202002L : __cplusplus < 202002L
#error "jz.hpp needs C++20, use jz.h with older versions"
#endif

#include "jz.h"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace jz {

/*
 * Stands for a name, to compare names like numbers. The compiler computes it
 * for constants, so it works in a `switch` too:
 *
 *   switch (*value.member("Event")) {
 *     case jz::id("Hit"): ...
 *     case jz::id("Died"): ...
 *   }
 */
class id
{
public:
  constexpr id(const char* name) : raw_(jz_id_of(name)) {}

  constexpr id(std::string_view name)
    : raw_(jz_id_of_text(name.data(), name.size())) {}

  static constexpr id
  adopt(jz_id raw) { return id(raw); }

  constexpr
  operator jz_id() const { return raw_; }

  friend constexpr bool
  operator==(id, id) = default;

private:
  constexpr explicit id(jz_id raw) : raw_(raw) {}

  jz_id raw_;
};

/* Return it from a function with a jz::result to stop the script */
class error
{
public:
  explicit error(std::string message) : message_(std::move(message)) {}

  const std::string&
  message() const { return message_; }

private:
  std::string message_;
};

/* What a function returns when it can fail: either a value or an error */
template <class T>
class result
{
public:
  template <class U = T>
    requires std::convertible_to<U&&, T>
          && (!std::same_as<std::remove_cvref_t<U>, result>)
  result(U&& value) : value_(std::in_place, std::forward<U>(value)) {}

  result(const jz::error& error) : message_(error.message()) {}

  explicit
  operator bool() const { return value_.has_value(); }

  /* Only when there is a value */
  T&
  operator*() & { return *value_; }

  const T&
  operator*() const& { return *value_; }

  T&&
  operator*() && { return *std::move(value_); }

  /* Empty when there is a value */
  const std::string&
  message() const { return message_; }

private:
  std::optional<T> value_;
  std::string message_;
};

template <>
class result<void>
{
public:
  result() = default;

  result(const jz::error& error) : ok_(false), message_(error.message()) {}

  explicit
  operator bool() const { return ok_; }

  const std::string&
  message() const { return message_; }

private:
  bool ok_ = true;
  std::string message_;
};

/*
 * Specialize it to connect a C++ type to a type of the script. Fields are
 * copied for a normal struct, and an `external struct` holds a pointer:
 *
 *   template <>
 *   inline constexpr auto jz::type_of<vec2> = jz::as_struct(
 *     "Vec2", jz::field("x", &vec2::x), jz::field("y", &vec2::y));
 *
 *   template <>
 *   inline constexpr auto jz::type_of<texture> = jz::as_handle("Texture");
 *
 * An enum is a C++ enum when no member has values. Otherwise it is a
 * std::variant with a type of its own for each member:
 *
 *   template <>
 *   inline constexpr auto jz::type_of<state> = jz::as_enum(
 *     "State", jz::member("Idle", state::idle),
 *     jz::member("Running", state::running));
 *
 *   using event = std::variant<hit, died>;
 *
 *   template <>
 *   inline constexpr auto jz::type_of<event> = jz::as_enum(
 *     "Event", jz::member<hit>("Hit", jz::field("amount", &hit::amount)),
 *     jz::member<died>("Died"));
 *
 * Every handle type needs a name of its own, because only the name is checked
 * before the pointer is cast.
 */
template <class T>
inline constexpr auto type_of = nullptr;

struct name
{
  constexpr name(const char* name_text) : text(name_text), id(name_text) {}

  constexpr name(jz_name raw) : text(raw.text), id(jz::id::adopt(raw.id)) {}

  const char* text;
  jz::id id;
};

template <class C, class M>
struct field
{
  constexpr field(const char* field_name, M C::* field_member)
    : name(field_name), member(field_member) {}

  jz::name name;
  M C::* member;
};

template <class... Fields>
struct struct_info
{
  jz::name name;
  std::tuple<Fields...> fields;
};

struct handle_info
{
  jz::name name;
};

template <class E>
struct enum_constant
{
  jz::name name;
  E value;
};

template <class T, class... Fields>
struct enum_alternative
{
  using type = T;

  jz::name name;
  std::tuple<Fields...> fields;
};

template <class... Members>
struct enum_info
{
  jz::name name;
  std::tuple<Members...> members;
};

template <class... C, class... M>
constexpr struct_info<field<C, M>...>
as_struct(const char* name, field<C, M>... fields)
{
  return {name, {fields...}};
}

constexpr handle_info
as_handle(const char* name)
{
  return {name};
}

template <class E>
  requires std::is_enum_v<E>
constexpr enum_constant<E>
member(const char* name, E value)
{
  return {name, value};
}

template <class T, class... M>
constexpr enum_alternative<T, field<T, M>...>
member(const char* name, field<T, M>... fields)
{
  return {name, {fields...}};
}

template <class... Members>
constexpr enum_info<Members...>
as_enum(const char* name, Members... members)
{
  return {name, {members...}};
}

/*
 * Converts values of one type, and can be specialized for others:
 *
 *   static bool load(jz_script* script, jz_value from, T& out);
 *   static bool save(jz_script* script, const T& from, jz_value* out);
 *
 * `load` borrows the value, and can leave anything in `out` when it fails.
 * `save` creates a value that `out` owns, and only sets it when it succeeds.
 * It can explain a failure with jz_script_error, and take a T&& when T can't be
 * copied. Either can be left out.
 *
 *   static constexpr const char* type = "float";
 *
 * This is the type in the script, which is checked when it loads. Without it,
 * any type is fine until a value doesn't fit.
 */
template <class T>
struct converter;

template <class T>
concept readable = std::default_initializable<T>
                && requires(jz_script* script, jz_value from, T& out) {
                     {
                       converter<T>::load(script, from, out)
                     } -> std::same_as<bool>;
                   };

/* A `const T&` needs a copy, which a std::unique_ptr doesn't have */
template <class T>
concept writable = requires(jz_script* script, T&& from, jz_value* out) {
  {
    converter<std::remove_cvref_t<T>>::save(script, std::forward<T>(from), out)
  } -> std::same_as<bool>;
};

/*
 * Owns a reference to a value of any type, and keeps its script loaded. So it
 * can stay for as long as you like, but only on the same thread.
 */
class value
{
public:
  value() : raw_(jz_null()) {}

  value(const value& other)
    : script_(jz_script_retain(other.script_)), raw_(jz_retain(other.raw_)) {}

  value(value&& other) noexcept
    : script_(std::exchange(other.script_, nullptr)),
      raw_(std::exchange(other.raw_, jz_null())) {}

  value&
  operator=(value other) noexcept
  {
    std::swap(script_, other.script_);
    std::swap(raw_, other.raw_);
    return *this;
  }

  ~value()
  {
    jz_release(raw_);
    jz_script_release(script_);
  }

  /* Takes over a reference to the value, for example of a new one */
  static value
  adopt(jz_script* script, jz_value raw)
  {
    value owned;
    owned.script_ = jz_script_retain(script);
    owned.raw_ = raw;
    return owned;
  }

  /* Adds a reference, for example to an argument */
  static value
  retain(jz_script* script, jz_value raw)
  {
    return adopt(script, jz_retain(raw));
  }

  /* Borrows the value for functions of jz.h */
  jz_value
  get() const { return raw_; }

  /* Borrows the script, which is NULL for a null that C++ made */
  jz_script*
  script() const { return script_; }

  /*
   * Gives the reference to the caller, and leaves null. Something else has to
   * keep the script loaded then.
   */
  [[nodiscard]] jz_value
  release() noexcept { return std::exchange(raw_, jz_null()); }

  bool
  is_null() const { return jz_is_null(raw_); }

  /*
   * These return nothing when the value has another type. A std::string_view is
   * valid as long as this value, and a name as long as the script.
   */
  template <readable T>
  std::optional<T>
  as() const { return read<T>(raw_); }

  jz_kind
  kind() const { return jz_get_kind(raw_); }

  /* The name of a struct, an enum or a handle */
  std::optional<name>
  type() const
  {
    jz_name found;
    return jz_get_type(raw_, &found) ? std::optional<name>(found)
                                     : std::nullopt;
  }

  /* For a value of any enum. The values of the member are fields */
  std::optional<name>
  member() const
  {
    jz_name found;
    return jz_get_member(raw_, &found) ? std::optional<name>(found)
                                       : std::nullopt;
  }

  /* The same, but only when this belongs to the enum */
  std::optional<id>
  member(id enum_name) const
  {
    jz_id found;
    return jz_get_enum(raw_, enum_name, &found)
           ? std::optional(id::adopt(found))
           : std::nullopt;
  }

  template <readable T = value>
  std::optional<T>
  field(id name) const
  {
    jz_value found;
    return jz_get_field(raw_, name, &found) ? read<T>(found) : std::nullopt;
  }

  /* Nothing after the last one */
  std::optional<std::pair<name, value>>
  field_at(size_t index) const
  {
    jz_name found;
    jz_value item;
    if (!jz_get_field_at(raw_, index, &found, &item)) {
      return std::nullopt;
    }
    return std::pair(name(found), retain(script_, item));
  }

  /* Of an array or a dictionary */
  std::optional<size_t>
  size() const
  {
    size_t count;
    return jz_get_count(raw_, &count) ? std::optional(count) : std::nullopt;
  }

  template <readable T = value>
  std::optional<T>
  item(size_t index) const
  {
    jz_value found;
    return jz_get_item(raw_, index, &found) ? read<T>(found) : std::nullopt;
  }

  /* What a dictionary has for the key */
  template <readable T = value, class K>
  std::optional<T>
  entry(K key) const
    requires writable<K>
  {
    jz_value raw_key;
    jz_value found;
    if (kind() != JZ_KIND_DICT
        || !converter<K>::save(script_, std::move(key), &raw_key)) {
      return std::nullopt;
    }
    bool has_key = jz_get_entry(raw_, raw_key, &found);
    jz_release(raw_key);
    return has_key ? read<T>(found) : std::nullopt;
  }

  /* In the order in which the keys were added */
  std::optional<std::pair<value, value>>
  entry_at(size_t index) const
  {
    jz_value key;
    jz_value item;
    if (!jz_get_entry_at(raw_, index, &key, &item)) {
      return std::nullopt;
    }
    return std::pair(retain(script_, key), retain(script_, item));
  }

private:
  template <class T>
  std::optional<T>
  read(jz_value from) const
  {
    T out{};
    return converter<T>::load(script_, from, out)
           ? std::optional<T>(std::move(out))
           : std::nullopt;
  }

  jz_script* script_ = nullptr;
  jz_value raw_;
};

namespace detail {

template <class T, class... Options>
concept one_of = (std::same_as<T, Options> || ...);

/* The types that std::in_range accepts */
template <class T>
concept integer = std::integral<T> && std::same_as<T, std::remove_cv_t<T>>
               && !one_of<T, bool, char, wchar_t, char8_t, char16_t, char32_t>;

template <class T>
concept structure = requires { type_of<T>.fields; };

template <class T>
concept enumeration = requires { type_of<T>.members; };

template <class T>
concept handle =
  std::same_as<const handle_info, decltype(type_of<std::remove_cv_t<T>>)>;

/* How to pass on a T inside of From, which is moved when From is a temporary */
template <class From, class T>
using part_of = std::conditional_t<std::is_lvalue_reference_v<From>
                                     || std::is_const_v<From>,
                                   const T&, T&&>;

} // namespace detail

template <>
struct converter<value>
{
  static bool
  load(jz_script* script, jz_value from, value& out)
  {
    out = value::retain(script, from);
    return true;
  }

  /* Objects can point into their script, which this one doesn't keep loaded */
  static bool
  save(jz_script* script, value from, jz_value* out)
  {
    bool is_foreign = from.script() && from.script() != script;
    if (is_foreign && jz_get_kind(from.get()) > JZ_KIND_STRING) {
      jz_script_error(script, "The value belongs to another script");
      return false;
    }

    *out = from.release();
    return true;
  }
};

template <>
struct converter<bool>
{
  static constexpr const char* type = "bool";

  static bool
  load(jz_script*, jz_value from, bool& out) { return jz_get_bool(from, &out); }

  static bool
  save(jz_script*, bool from, jz_value* out)
  {
    *out = jz_bool(from);
    return true;
  }
};

/* Fails for numbers that don't fit, instead of changing them */
template <detail::integer T>
struct converter<T>
{
  static constexpr const char* type = "int";

  static bool
  load(jz_script*, jz_value from, T& out)
  {
    int32_t number;
    if (!jz_get_int(from, &number) || !std::in_range<T>(number)) {
      return false;
    }

    out = static_cast<T>(number);
    return true;
  }

  static bool
  save(jz_script* script, T from, jz_value* out)
  {
    if (!std::in_range<int32_t>(from)) {
      jz_script_error(script, "The number %s doesn't fit into an int",
                      std::to_string(from).c_str());
      return false;
    }

    *out = jz_int(static_cast<int32_t>(from));
    return true;
  }
};

/* Jazz has 32-bit floats, so a double loses precision */
template <class T>
  requires detail::one_of<T, float, double>
struct converter<T>
{
  static constexpr const char* type = "float";

  static bool
  load(jz_script*, jz_value from, T& out)
  {
    float number;
    if (!jz_get_float(from, &number)) {
      return false;
    }

    out = number;
    return true;
  }

  static bool
  save(jz_script*, T from, jz_value* out)
  {
    *out = jz_float(static_cast<float>(from));
    return true;
  }
};

/* Borrows the text, so a function can't keep it after it returns */
template <>
struct converter<std::string_view>
{
  static constexpr const char* type = "string";

  static bool
  load(jz_script*, jz_value from, std::string_view& out)
  {
    const char* text;
    size_t length;
    if (!jz_get_string(from, &text, &length)) {
      return false;
    }

    out = {text, length};
    return true;
  }

  static bool
  save(jz_script*, std::string_view from, jz_value* out)
  {
    return jz_new_string(from.empty() ? "" : from.data(), from.size(), out);
  }
};

template <>
struct converter<std::string>
{
  static constexpr const char* type = "string";

  static bool
  load(jz_script* script, jz_value from, std::string& out)
  {
    std::string_view text;
    if (!converter<std::string_view>::load(script, from, text)) {
      return false;
    }

    out = text;
    return true;
  }

  static bool
  save(jz_script*, const std::string& from, jz_value* out)
  {
    return jz_new_string(from.data(), from.size(), out);
  }
};

template <>
struct converter<const char*>
{
  static constexpr const char* type = "string";

  static bool
  save(jz_script* script, const char* from, jz_value* out)
  {
    if (!from) {
      *out = jz_null();
      return true;
    }

    return converter<std::string_view>::save(script, from, out);
  }
};

template <class T>
struct converter<std::optional<T>>
{
  static bool
  load(jz_script* script, jz_value from, std::optional<T>& out)
    requires readable<T>
  {
    if (jz_is_null(from)) {
      out.reset();
      return true;
    }

    return converter<T>::load(script, from, out.emplace());
  }

  template <class From>
  static bool
  save(jz_script* script, From&& from, jz_value* out)
    requires writable<detail::part_of<From, T>>
  {
    if (!from) {
      *out = jz_null();
      return true;
    }

    return converter<T>::save(
      script, static_cast<detail::part_of<From, T>>(*from), out);
  }
};

template <class T>
struct converter<std::vector<T>>
{
  static bool
  load(jz_script* script, jz_value from, std::vector<T>& out)
    requires readable<T>
  {
    size_t length;
    if (jz_get_kind(from) != JZ_KIND_ARRAY || !jz_get_count(from, &length)) {
      return false;
    }

    out.clear();
    out.reserve(length);
    for (size_t i = 0; i < length; ++i) {
      jz_value raw;
      T item{};
      if (!jz_get_item(from, i, &raw)
          || !converter<T>::load(script, raw, item)) {
        return false;
      }
      out.push_back(std::move(item));
    }
    return true;
  }

  template <class From>
  static bool
  save(jz_script* script, From&& from, jz_value* out)
    requires writable<detail::part_of<From, T>>
  {
    jz_value array;
    if (!jz_new_array(&array)) {
      return false;
    }

    for (auto&& item : from) {
      jz_value raw;
      if (!converter<T>::save(
            script, static_cast<detail::part_of<From, T>>(item), &raw)
          || !jz_array_push(&array, raw)) {
        jz_release(array);
        return false;
      }
    }

    *out = array;
    return true;
  }
};

namespace detail {

template <class K, class V, class Entries>
struct dict_converter
{
  static bool
  load(jz_script* script, jz_value from, Entries& out)
    requires readable<K> && readable<V>
  {
    size_t count;
    if (jz_get_kind(from) != JZ_KIND_DICT || !jz_get_count(from, &count)) {
      return false;
    }

    out.clear();
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      jz_value raw_key;
      jz_value raw_item;
      K key{};
      V item{};
      if (!jz_get_entry_at(from, i, &raw_key, &raw_item)
          || !converter<K>::load(script, raw_key, key)
          || !converter<V>::load(script, raw_item, item)) {
        return false;
      }
      out.insert(out.end(), std::pair<K, V>(std::move(key), std::move(item)));
    }
    return true;
  }

  template <class From>
  static bool
  save(jz_script* script, From&& from, jz_value* out)
    requires writable<const K&> && writable<part_of<From, V>>
  {
    jz_value dict;
    if (!jz_new_dict(&dict)) {
      return false;
    }

    for (auto&& [key, item] : from) {
      if (!put(script, dict, key,
               static_cast<part_of<From, V>>(item))) {
        jz_release(dict);
        return false;
      }
    }

    *out = dict;
    return true;
  }

private:
  template <class Item>
  static bool
  put(jz_script* script, jz_value& dict, const K& key, Item&& item)
  {
    jz_value raw_key;
    jz_value raw_item;
    if (!converter<K>::save(script, key, &raw_key)) {
      return false;
    }
    if (!converter<V>::save(script, std::forward<Item>(item), &raw_item)) {
      jz_release(raw_key);
      return false;
    }
    if (!jz_dict_put(&dict, raw_key, raw_item)) {
      jz_script_error(script, "Can't add a key to the dictionary, it must be "
                              "int, bool, string or an enum");
      return false;
    }
    return true;
  }
};

} // namespace detail

/* The order of the entries is lost, because the map has none */
template <class K, class V, class... Options>
struct converter<std::unordered_map<K, V, Options...>>
  : detail::dict_converter<K, V, std::unordered_map<K, V, Options...>>
{};

/* Keeps the order of the entries */
template <class K, class V>
struct converter<std::vector<std::pair<K, V>>>
  : detail::dict_converter<K, V, std::vector<std::pair<K, V>>>
{};

namespace detail {

template <class T, class... Fields>
bool
read_fields(jz_script* script, jz_value from, T& out,
            const std::tuple<Fields...>& fields)
{
  auto read_field = [&](const auto& field) {
    using type = std::remove_cvref_t<decltype(out.*field.member)>;
    static_assert(readable<type>, "This field can't be read from Jazz");
    jz_value raw;
    return jz_get_field(from, field.name.id, &raw)
        && converter<type>::load(script, raw, out.*field.member);
  };
  return std::apply(
    [&](const auto&... all) { return (read_field(all) && ...); }, fields);
}

/* Takes over the target, and only sets `out` when it succeeds */
template <class From, class... Fields>
bool
write_fields(jz_script* script, const name& name, From&& from,
             const std::tuple<Fields...>& fields, jz_value target,
             jz_value* out)
{
  auto write_field = [&](const auto& field) {
    using type = std::remove_cvref_t<decltype(from.*field.member)>;
    using part = part_of<From, type>;
    static_assert(writable<part>, "This field can't be written to Jazz");
    jz_value raw;
    if (!converter<type>::save(script, static_cast<part>(from.*field.member),
                                &raw)) {
      return false;
    }
    if (!jz_set_field(&target, field.name.id, raw)) {
      jz_script_error(script,
                      "The field `%s.%s` is missing or has another type",
                      name.text, field.name.text);
      return false;
    }
    return true;
  };
  if (!std::apply([&](const auto&... all) { return (write_field(all) && ...); },
                  fields)) {
    jz_release(target);
    return false;
  }

  *out = target;
  return true;
}

inline bool
new_member(jz_script* script, const name& name, const jz::name& member,
           jz_value* out)
{
  if (!jz_new_enum(script, name.id, member.id, out)) {
    jz_script_error(script,
                    "Can't create `%s.%s`, the script has to declare it",
                    name.text, member.text);
    return false;
  }
  return true;
}

} // namespace detail

template <detail::structure T>
struct converter<T>
{
  static bool
  load(jz_script* script, jz_value from, T& out)
  {
    return detail::read_fields(script, from, out, type_of<T>.fields);
  }

  template <class From>
  static bool
  save(jz_script* script, From&& from, jz_value* out)
  {
    const name& name = type_of<T>.name;
    jz_value target;
    if (!jz_new_struct(script, name.id, &target)) {
      jz_script_error(script, "Can't create `%s`, the script has to declare it",
                      name.text);
      return false;
    }

    return detail::write_fields(script, name, std::forward<From>(from),
                                type_of<T>.fields, target, out);
  }
};

/*
 * A copy of a struct like any other, but nullptr is null, and a struct can have
 * a field of its own type. Pointers that form a cycle never end.
 */
template <class T>
  requires detail::structure<std::remove_cv_t<T>>
struct converter<std::shared_ptr<T>>
{
  using type = std::remove_cv_t<T>;

  static bool
  load(jz_script* script, jz_value from, std::shared_ptr<T>& out)
    requires readable<type>
  {
    if (jz_is_null(from)) {
      out.reset();
      return true;
    }

    auto copy = std::make_shared<type>();
    if (!converter<type>::load(script, from, *copy)) {
      return false;
    }

    out = std::move(copy);
    return true;
  }

  static bool
  save(jz_script* script, const std::shared_ptr<T>& from, jz_value* out)
    requires writable<const type&>
  {
    if (!from) {
      *out = jz_null();
      return true;
    }

    return converter<type>::save(script, std::as_const(*from), out);
  }
};

template <detail::enumeration T>
  requires std::is_enum_v<T>
struct converter<T>
{
  static bool
  load(jz_script*, jz_value from, T& out)
  {
    jz_id name;
    if (!jz_get_enum(from, type_of<T>.name.id, &name)) {
      return false;
    }

    auto read_member = [&](const auto& member) {
      if (member.name.id != name) {
        return false;
      }
      out = member.value;
      return true;
    };
    return std::apply(
      [&](const auto&... all) { return (read_member(all) || ...); },
      type_of<T>.members);
  }

  static bool
  save(jz_script* script, T from, jz_value* out)
  {
    const name* name = nullptr;
    auto find_member = [&](const auto& member) {
      if (member.value != from) {
        return false;
      }
      name = &member.name;
      return true;
    };
    if (!std::apply(
          [&](const auto&... all) { return (find_member(all) || ...); },
          type_of<T>.members)) {
      jz_script_error(script, "`%s` has no member with the value of the host",
                      type_of<T>.name.text);
      return false;
    }

    return detail::new_member(script, type_of<T>.name, *name, out);
  }
};

template <class... Ts>
  requires detail::enumeration<std::variant<Ts...>>
struct converter<std::variant<Ts...>>
{
  using type = std::variant<Ts...>;

  static bool
  load(jz_script* script, jz_value from, type& out)
  {
    jz_id name;
    if (!jz_get_enum(from, type_of<type>.name.id, &name)) {
      return false;
    }

    auto read_member = [&]<class M>(const M& member) {
      if (member.name.id != name) {
        return false;
      }
      typename M::type values{};
      if (!detail::read_fields(script, from, values, member.fields)) {
        return false;
      }
      out = std::move(values);
      return true;
    };
    return std::apply(
      [&](const auto&... all) { return (read_member(all) || ...); },
      type_of<type>.members);
  }

  template <class From>
  static bool
  save(jz_script* script, From&& from, jz_value* out)
  {
    const name& name = type_of<type>.name;
    auto write_member = [&]<class M>(const M& member) {
      using part = detail::part_of<From, typename M::type>;
      auto* values = std::get_if<typename M::type>(&from);
      jz_value target;
      return values && detail::new_member(script, name, member.name, &target)
          && detail::write_fields(script, member.name,
                                  static_cast<part>(*values), member.fields,
                                  target, out);
    };
    return std::apply(
      [&]<class... M>(const M&... all) {
        static_assert((is_listed_once<Ts, M...> && ...),
                      "List every type of the variant once in jz::as_enum");
        return (write_member(all) || ...);
      },
      type_of<type>.members);
  }

private:
  template <class T, class... M>
  static constexpr bool is_listed_once =
    (int(std::same_as<T, typename M::type>) + ... + 0) == 1;
};

namespace detail {

inline void
report_missing(jz_script* script, const name& name)
{
  jz_script_error(script, "Can't create `%s`, the script has to declare it",
                  name.text);
}

inline bool
write_handle(jz_script* script, const name& name, void* pointer,
             void (*release)(void*), jz_value* out)
{
  if (!pointer) {
    *out = jz_null();
    return true;
  }

  if (!jz_new_handle(script, name.id, pointer, release, out)) {
    report_missing(script, name);
    return false;
  }
  return true;
}

} // namespace detail

/* The host keeps the object, which has to outlive the script */
template <detail::handle T>
struct converter<T*>
{
  static bool
  load(jz_script*, jz_value from, T*& out)
  {
    if (jz_is_null(from)) {
      out = nullptr;
      return true;
    }

    void* pointer;
    if (!jz_get_handle(from, type_of<std::remove_cv_t<T>>.name.id,
                       &pointer)) {
      return false;
    }

    out = static_cast<T*>(pointer);
    return true;
  }

  static bool
  save(jz_script* script, T* from, jz_value* out)
    requires(!std::is_const_v<T>)
  {
    return detail::write_handle(script, type_of<T>.name, from, nullptr, out);
  }
};

/* The script owns the object, and deletes it when nothing uses it anymore */
template <detail::handle T>
  requires(!std::is_const_v<T>)
struct converter<std::unique_ptr<T>>
{
  static bool
  save(jz_script* script, std::unique_ptr<T>&& from, jz_value* out)
  {
    auto release = [](void* pointer) { delete static_cast<T*>(pointer); };
    if (!detail::write_handle(script, type_of<T>.name, from.get(), release,
                              out)) {
      return false;
    }

    static_cast<void>(from.release());
    return true;
  }
};

/*
 * The script and the host own the object together. Only handles that were
 * written as a std::shared_ptr can be read as one.
 */
template <detail::handle T>
struct converter<std::shared_ptr<T>>
{
  using type = std::remove_cv_t<T>;

  static bool
  load(jz_script*, jz_value from, std::shared_ptr<T>& out)
  {
    if (jz_is_null(from)) {
      out.reset();
      return true;
    }

    void* owner;
    if (!jz_get_handle_owner(from, type_of<type>.name.id, &owner)) {
      return false;
    }

    out = *static_cast<std::shared_ptr<type>*>(owner);
    return true;
  }

  static bool
  save(jz_script* script, std::shared_ptr<T> from, jz_value* out)
    requires(!std::is_const_v<T>)
  {
    if (!from) {
      *out = jz_null();
      return true;
    }

    void* pointer = from.get();
    auto release = [](void* owner) {
      delete static_cast<std::shared_ptr<T>*>(owner);
    };
    std::unique_ptr<std::shared_ptr<T>> owner(
      new (std::nothrow) std::shared_ptr<T>(std::move(from)));
    if (!owner) {
      return false;
    }
    if (!jz_new_shared_handle(script, type_of<T>.name.id, pointer, owner.get(),
                              release, out)) {
      detail::report_missing(script, type_of<T>.name);
      return false;
    }

    static_cast<void>(owner.release());
    return true;
  }
};

namespace detail {

template <class R>
struct call_result
{
  using type = std::optional<R>;
};

template <>
struct call_result<void>
{
  using type = bool;
};

} // namespace detail

template <class S>
class function;

namespace detail {

/*
 * How a script spells a type. What the host gets can be null for a pointer, so
 * it is optional. What the script gets isn't, as the script can declare either,
 * and null only fails if it comes up.
 */
template <class T>
struct spelling
{
  static std::string
  of(bool) { return "_"; }
};

template <class T>
std::string
spell(bool into_host)
{
  if constexpr (requires { std::string(converter<T>::type); }) {
    return converter<T>::type;
  } else if constexpr (requires { type_of<T>.name.text; }) {
    return type_of<T>.name.text;
  } else {
    return spelling<T>::of(into_host);
  }
}

template <class T>
struct pointer_spelling
{
  static std::string
  of(bool into_host)
  {
    return (into_host ? "?" : "") + spell<std::remove_cv_t<T>>(into_host);
  }
};

template <handle T>
struct spelling<T*> : pointer_spelling<T>
{};

template <class T>
struct spelling<std::unique_ptr<T>> : pointer_spelling<T>
{};

template <class T>
struct spelling<std::shared_ptr<T>> : pointer_spelling<T>
{};

template <class T>
struct spelling<std::optional<T>>
{
  static std::string
  of(bool into_host)
  {
    std::string inner = spell<T>(into_host);
    return inner.starts_with('?') || inner == "_" ? inner : "?" + inner;
  }
};

template <class T>
struct spelling<std::vector<T>>
{
  static std::string
  of(bool into_host) { return "[" + spell<T>(into_host) + "]"; }
};

template <class K, class V>
struct dict_spelling
{
  static std::string
  of(bool into_host)
  {
    return "[" + spell<K>(into_host) + ": " + spell<V>(into_host) + "]";
  }
};

template <class K, class V, class... Options>
struct spelling<std::unordered_map<K, V, Options...>> : dict_spelling<K, V>
{};

template <class K, class V>
struct spelling<std::vector<std::pair<K, V>>> : dict_spelling<K, V>
{};

template <class T>
struct spelling<result<T>>
{
  static std::string
  of(bool into_host) { return spell<T>(into_host); }
};

/* The arguments go the other way */
template <class R, class... Args>
std::string
spell_function(bool into_host)
{
  std::string text = "(";
  ((text += (text.size() > 1 ? ", " : "")
          + spell<std::remove_cvref_t<Args>>(!into_host)),
   ...);
  text += ")";
  if constexpr (!std::is_void_v<R> && !std::same_as<R, result<void>>) {
    text += " -> " + spell<std::remove_cvref_t<R>>(into_host);
  }
  return text;
}

template <class R, class... Args>
struct spelling<function<R(Args...)>>
{
  static std::string
  of(bool into_host) { return spell_function<R, Args...>(into_host); }
};

} // namespace detail

/*
 * A function of a script, or an empty one. Keeps the script loaded. A call
 * returns a std::optional, or a bool for void. It is empty or false after a
 * failure, which was reported already.
 */
template <class R, class... Args>
class function<R(Args...)>
{
  static_assert(std::is_void_v<R> || readable<R>,
                "This result can't be read from Jazz");
  static_assert(!std::same_as<R, std::string_view>,
                "The text is gone after the call, return a std::string");

public:
  using result = typename detail::call_result<R>::type;

  function() = default;

  explicit function(value callee) : callee_(std::move(callee)) {}

  explicit
  operator bool() const
  {
    return jz_get_kind(callee_.get()) == JZ_KIND_FUNCTION;
  }

  const value&
  get() const { return callee_; }

  /* Move a value into it that nothing else uses, so that it isn't copied */
  result
  operator()(Args... args) const
  {
    if (!*this) {
      return result();
    }

    jz_script* script = callee_.script();
    jz_value raw[sizeof...(Args) + 1];
    size_t count = 0;
    if (!(save(script, std::forward<Args>(args), raw, count) && ...)) {
      while (count > 0) {
        jz_release(raw[--count]);
      }
      return result();
    }

    jz_value out;
    if (!jz_call(callee_.get(), raw, count, &out)) {
      return result();
    }
    return read(value::adopt(script, out));
  }

private:
  template <class T>
  static bool
  save(jz_script* script, T&& arg, jz_value* raw, size_t& count)
  {
    using type = std::remove_cvref_t<T>;
    static_assert(writable<T>, "This argument can't be written to Jazz");
    if (!converter<type>::save(script, std::forward<T>(arg), &raw[count])) {
      return false;
    }
    ++count;
    return true;
  }

  static result
  read(const value& out)
  {
    if constexpr (std::is_void_v<R>) {
      return true;
    } else {
      result converted = out.template as<R>();
      if (!converted) {
        jz_script_error(out.script(),
                        "The result doesn't fit the type of the host");
      }
      return converted;
    }
  }

  value callee_;
};

template <class S>
struct converter<function<S>>
{
  static bool
  load(jz_script* script, jz_value from, function<S>& out)
  {
    out = function<S>(value::retain(script, from));
    return static_cast<bool>(out);
  }

  static bool
  save(jz_script* script, const function<S>& from, jz_value* out)
  {
    return converter<value>::save(script, from.get(), out);
  }
};

/*
 * A loaded script, or an empty one. Copies share it, and it stays loaded as
 * long as something uses it, also values and functions.
 */
class script
{
public:
  script() = default;

  script(const script& other) : raw_(jz_script_retain(other.raw_)) {}

  script(script&& other) noexcept : raw_(std::exchange(other.raw_, nullptr)) {}

  script&
  operator=(script other) noexcept
  {
    std::swap(raw_, other.raw_);
    return *this;
  }

  ~script() { jz_script_release(raw_); }

  /* Takes over a reference */
  static script
  adopt(jz_script* raw)
  {
    script owned;
    owned.raw_ = raw;
    return owned;
  }

  /* Adds a reference */
  static script
  retain(jz_script* raw) { return adopt(jz_script_retain(raw)); }

  explicit
  operator bool() const { return raw_ != nullptr; }

  jz_script*
  get() const { return raw_; }

  /* Runs what is outside of functions. Calls don't need it */
  bool
  run() const { return jz_script_run(raw_); }

  /*
   * Finds a function by its full name, like "game.update" or "Player.heal".
   * Empty when there is none, or when it has another type, which is reported.
   */
  template <class S>
  [[nodiscard]] function<S>
  find(const char* name) const
  {
    jz_value found;
    std::string type = detail::spell<function<S>>(true);
    return jz_script_find(raw_, name, type.c_str(), &found)
           ? function<S>(value::adopt(raw_, found))
           : function<S>();
  }

  /* A new value, or nothing when the script doesn't have its type */
  template <writable T>
  [[nodiscard]] std::optional<value>
  make(T from) const
  {
    jz_value out;
    if (!raw_ || !converter<T>::save(raw_, std::move(from), &out)) {
      return std::nullopt;
    }
    return value::adopt(raw_, out);
  }

  /*
   * What a type parameter of the running `external` function stands for. The
   * text is spelled like in a script, for example "[int]"
   */
  std::optional<name>
  type_arg(size_t index) const
  {
    jz_name found;
    return raw_ && jz_script_type_arg(raw_, index, &found)
           ? std::optional<name>(found)
           : std::nullopt;
  }

private:
  jz_script* raw_ = nullptr;
};

namespace detail {

template <class R, class... Args>
struct signature
{};

/*
 * These are never defined, only their return types matter. They also take
 * functions that are noexcept.
 */
template <class R, class... Args>
signature<R, Args...>
signature_of(R (*)(Args...));

template <class C, class R, class... Args>
signature<R, C&, Args...>
signature_of(R (C::*)(Args...));

template <class C, class R, class... Args>
signature<R, C&, Args...>
signature_of(R (C::*)(Args...) &);

template <class C, class R, class... Args>
signature<R, const C&, Args...>
signature_of(R (C::*)(Args...) const);

template <class C, class R, class... Args>
signature<R, const C&, Args...>
signature_of(R (C::*)(Args...) const&);

template <class C, class M>
  requires std::is_object_v<M>
signature<const M&, const C&>
signature_of(M C::*);

template <class R, class Self, class... Args>
signature<R, Args...>
without_self(signature<R, Self, Args...>);

template <class F>
struct function_traits
{};

template <class F>
  requires std::is_pointer_v<F> || std::is_member_pointer_v<F>
struct function_traits<F>
{
  using type = decltype(signature_of(std::declval<F>()));
};

/* Lambdas and other objects with a single operator() */
template <class F>
  requires std::is_member_function_pointer_v<decltype(&F::operator())>
struct function_traits<F>
{
  using type = decltype(without_self(signature_of(&F::operator())));
};

template <class F>
concept bindable = requires { typename function_traits<F>::type; };

/* Keeps an argument until the function returns */
template <class P>
class argument
{
  using type = std::remove_cvref_t<P>;
  static_assert(!handle<type>, "Take a handle as a reference or a pointer");
  static_assert(handle<type> || readable<type>,
                "This parameter can't be read from Jazz");
  static_assert(!std::is_lvalue_reference_v<P>
                  || std::is_const_v<std::remove_reference_t<P>>,
                "The function gets a copy, so take it by value or const&");

public:
  bool
  read(jz_script* script, jz_value from)
  {
    return converter<type>::load(script, from, value_);
  }

  P&&
  get() { return static_cast<P&&>(value_); }

private:
  type value_{};
};

template <class T>
  requires handle<T>
class argument<T&>
{
public:
  bool
  read(jz_script* script, jz_value from)
  {
    return converter<T*>::load(script, from, pointer_) && pointer_;
  }

  T&
  get() { return *pointer_; }

private:
  T* pointer_ = nullptr;
};

template <class T>
inline constexpr bool is_result = false;

template <class T>
inline constexpr bool is_result<result<T>> = true;

template <class T>
bool
write_result(jz_script* script, T&& from, jz_value* out)
{
  using type = std::remove_cvref_t<T>;
  if constexpr (!is_result<type>) {
    static_assert(writable<T>, "This return type can't be written to Jazz");
    return converter<type>::save(script, std::forward<T>(from), out);
  } else if (!from) {
    jz_script_error(script, "%s", from.message().c_str());
    return false;
  } else if constexpr (std::same_as<type, result<void>>) {
    return true;
  } else {
    return write_result(script, *std::forward<T>(from), out);
  }
}

/* The function that C calls for an F, which `user` points to */
template <class F, bool takes_script, class R, class... Args>
struct external_call
{
  static std::string
  type() { return spell_function<R, Args...>(false); }

  /* An exception can't pass through C code, so noexcept ends the process */
  static bool
  call(jz_script* running, const jz_value* args, size_t, jz_value* out,
       void* user) noexcept
  {
    return call(running, args, out, *static_cast<F*>(user),
                std::index_sequence_for<Args...>());
  }

private:
  template <size_t... I>
  static bool
  call(jz_script* running, [[maybe_unused]] const jz_value* args,
       [[maybe_unused]] jz_value* out, F& function, std::index_sequence<I...>)
  {
    [[maybe_unused]] std::tuple<argument<Args>...> arguments;
    size_t position = 0;
    if (!((++position, std::get<I>(arguments).read(running, args[I])) && ...)) {
      jz_script_error(running,
                      "Argument %zu doesn't fit the type of the host function",
                      position);
      return false;
    }

    auto invoke = [&]() -> R {
      if constexpr (takes_script) {
        return std::invoke(function, script::retain(running),
                           std::get<I>(arguments).get()...);
      } else {
        return std::invoke(function, std::get<I>(arguments).get()...);
      }
    };
    if constexpr (std::is_void_v<R>) {
      invoke();
      return true;
    } else {
      return write_result(running, invoke(), out);
    }
  }
};

template <class F, class S = typename function_traits<F>::type>
struct external;

template <class F, class R, class... Args>
struct external<F, signature<R, Args...>>
  : external_call<F, false, R, Args...>
{};

template <class F, class R, class... Args>
struct external<F, signature<R, const script&, Args...>>
  : external_call<F, true, R, Args...>
{};

/* A copy of a function on the heap, which C releases when it took it */
template <class F>
class closure
{
public:
  explicit closure(F function)
    : pointer_(new (std::nothrow) F(std::move(function))) {}

  explicit
  operator bool() const { return pointer_ != nullptr; }

  void*
  get() const { return pointer_.get(); }

  void
  give_away() { static_cast<void>(pointer_.release()); }

  static void
  release(void* pointer) { delete static_cast<F*>(pointer); }

private:
  std::unique_ptr<F> pointer_;
};

template <class F>
void
report(const jz_report* problem, void* user) noexcept
{
  std::invoke(*static_cast<F*>(user), *problem);
}

template <class F>
bool
guard(void* user) noexcept
{
  return std::invoke(*static_cast<F*>(user));
}

template <class F>
bool
load(jz_source* source, const char* path, void* user) noexcept
{
  std::optional<std::string> text =
    std::invoke(*static_cast<F*>(user), std::string_view(path));
  return text && jz_source_set(source, text->data(), text->size());
}

} // namespace detail

/* The same as vm::bind, for a machine from C */
template <class F>
bool
bind(jz_vm* vm, const std::string& name, F&& function)
{
  using type = std::decay_t<F>;
  using external = detail::external<type>;
  detail::closure<type> state(std::forward<F>(function));
  if (!vm || !state
      || !jz_vm_register(vm, name.c_str(), external::type().c_str(),
                         external::call, state.get(), state.release)) {
    return false;
  }

  state.give_away();
  return true;
}

/* Every thread needs its own machine, and can't share values with others */
class vm
{
public:
  vm() : raw_(jz_vm_new()) {}

  /* False when out of memory. All functions fail then */
  explicit
  operator bool() const { return raw_ != nullptr; }

  jz_vm*
  get() const { return raw_.get(); }

  /*
   * Implements an `external` function with a function pointer, a lambda or a
   * member of a handle type, which gets `self`. Methods are named after their
   * struct, for example "Texture.width". Scripts that declare it with other
   * types don't load.
   *
   * With a `const jz::script&` before its other parameters, a function also
   * gets the script that calls it. A name can be bound again, but scripts that
   * are loaded keep the old function.
   */
  template <class F>
    requires detail::bindable<std::decay_t<F>>
  bool
  bind(const std::string& name, F&& function)
  {
    return jz::bind(get(), name, std::forward<F>(function));
  }

  /*
   * The loader gets a path, like "game/math.jz", and returns the text, or
   * std::nullopt when there is no such file.
   */
  template <class F>
    requires std::is_invocable_r_v<std::optional<std::string>,
                                   std::decay_t<F>&, std::string_view>
  bool
  set_loader(F&& loader)
  {
    using type = std::decay_t<F>;
    detail::closure<type> state(std::forward<F>(loader));
    if (!raw_ || !state) {
      return false;
    }

    jz_vm_set_loader(get(), detail::load<type>, state.get(), state.release);
    state.give_away();
    return true;
  }

  /*
   * Lets scripts import the packages in this directory, when the loader doesn't
   * have such a file. The directory added first wins.
   */
  bool
  add_packages(const std::string& directory)
  {
    return raw_ && jz_vm_add_packages(get(), directory.c_str());
  }

  /*
   * Runs Meson for packages with source code but without a library for this
   * system. Needs the directory of Jazz, which has its shared library, and this
   * file in `include`.
   */
  bool
  build_packages(const std::string& directory)
  {
    return raw_ && jz_vm_build_packages(get(), directory.c_str());
  }

  /*
   * The reporter gets every problem that would go to stderr otherwise. It can't
   * use the machine, and the texts are only valid until it returns.
   */
  template <class F>
    requires std::is_invocable_v<std::decay_t<F>&, const jz_report&>
  bool
  set_reporter(F&& reporter)
  {
    using type = std::decay_t<F>;
    detail::closure<type> state(std::forward<F>(reporter));
    if (!raw_ || !state) {
      return false;
    }

    jz_vm_set_reporter(get(), detail::report<type>, state.get(), state.release);
    state.give_away();
    return true;
  }

  /*
   * Asks the guard after this many steps, again and again. It returns false to
   * stop the script. A step is a round of a loop or a call in the script, and
   * each call from outside starts at zero. The guard can't use the machine.
   */
  template <class F>
    requires std::is_invocable_r_v<bool, std::decay_t<F>&>
  bool
  set_guard(uint32_t steps, F&& guard)
  {
    using type = std::decay_t<F>;
    detail::closure<type> state(std::forward<F>(guard));
    if (!raw_ || !state) {
      return false;
    }

    jz_vm_set_guard(get(), steps, detail::guard<type>, state.get(),
                    state.release);
    state.give_away();
    return true;
  }

  /* Returns the port, or 0 after reporting what is wrong. See jz_vm_debug */
  uint16_t
  debug(const std::string& address)
  {
    return raw_ ? jz_vm_debug(get(), address.c_str()) : uint16_t(0);
  }

  bool
  wait_for_debugger() { return raw_ && jz_vm_wait_for_debugger(get()); }

  /*
   * Gets the file from the loader, and checks and compiles it. Empty when
   * something is wrong, which was reported.
   */
  [[nodiscard]] script
  load(const std::string& path)
  {
    return raw_ ? script::adopt(jz_script_load(get(), path.c_str())) : script();
  }

  /* The same with a text. The file is only for reports */
  [[nodiscard]] script
  load(const std::string& file, std::string_view text)
  {
    return raw_ ? script::adopt(jz_script_load_text(
                    get(), file.c_str(), text.data(), text.size()))
                : script();
  }

private:
  struct deleter
  {
    void
    operator()(jz_vm* raw) const { jz_vm_free(raw); }
  };

  std::unique_ptr<jz_vm, deleter> raw_;
};

} // namespace jz
