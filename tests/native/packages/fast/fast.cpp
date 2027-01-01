#include "jz.hpp"
#include "jz_package.h"

#include <memory>

struct counter
{
  int32_t count = 0;

  int32_t
  next()
  {
    return ++count;
  }
};

struct point
{
  int32_t x;
  int32_t y;
};

template <>
inline constexpr auto jz::type_of<counter> = jz::as_handle("fast.Counter");

template <>
inline constexpr auto jz::type_of<point> =
  jz::as_struct("fast.Point", jz::field("x", &point::x), jz::field("y", &point::y));

bool
jz_package_init(jz_vm* vm)
{
  return jz::bind(vm, "fast.twice", [](int32_t n) { return 2 * n; })
      && jz::bind(vm, "fast.each",
                  [](std::vector<int32_t> items, jz::function<int32_t(int32_t)> f) {
                    for (int32_t& item : items) {
                      item = f(item).value_or(-1);
                    }
                    return items;
                  })
      && jz::bind(vm, "fast.newCounter", [] { return std::make_shared<counter>(); })
      && jz::bind(vm, "fast.Counter.next", &counter::next)
      && jz::bind(vm, "fast.swap", [](point p) { return point{p.y, p.x}; })
      && jz::bind(vm, "fast.typeName", [](const jz::script& script, jz::value) {
           return std::string(script.type_arg(0)->text);
         });
}
