#include "jz.hpp"
#include "jz_package.h"

#include <cstdint>
#include <memory>
#include <random>
#include <utility>
#include <vector>

class generator
{
public:
  explicit generator(uint32_t seed) : engine_(seed) {}

  jz::result<int32_t>
  between(int32_t min, int32_t max)
  {
    if (min > max) {
      return jz::error("The minimum is above the maximum");
    }

    /* The distributions of C++ give other numbers with every compiler */
    uint64_t count = static_cast<uint64_t>(int64_t{max} - min) + 1;
    return static_cast<int32_t>(min + static_cast<int64_t>(engine_() * count >> 32));
  }

  float
  fraction()
  {
    return static_cast<float>(engine_() >> 8) / (1 << 24);
  }

  /* In a generic function, a jz::value is an item of any type */
  std::vector<jz::value>
  shuffle(std::vector<jz::value> items)
  {
    for (size_t i = items.size(); i > 1; --i) {
      std::swap(items[i - 1], items[engine_() % i]);
    }
    return items;
  }

private:
  std::mt19937 engine_;
};

/* Scripts get a handle, and the generator is deleted after its last use */
template <>
inline constexpr auto jz::type_of<generator> = jz::as_handle("random.Random");

/* Runs for every script that uses the package */
bool
jz_package_init(jz_vm* vm)
{
  return jz::bind(vm, "random.create",
                  [] { return std::make_unique<generator>(std::random_device{}()); })
      && jz::bind(vm, "random.seeded",
                  [](int32_t seed) {
                    return std::make_unique<generator>(static_cast<uint32_t>(seed));
                  })
      && jz::bind(vm, "random.Random.between", &generator::between)
      && jz::bind(vm, "random.Random.fraction", &generator::fraction)
      && jz::bind(vm, "random.Random.shuffle", &generator::shuffle);
}
