#include "host.h"
#include "jz.hpp"

#include <emscripten.h>
#include <raylib.h>
#include <rlgl.h>

#include <cstdlib>
#include <string>
#include <vector>

/* The package in web/examples. worker.js and the page stand in for a window */

EM_ASYNC_JS(void, host_show, (const void* pixels, int width, int height), {
  await Module.screen.show(HEAPU8.slice(pixels, pixels + width * height * 4),
                           width, height);
});

/* Missing in raylib.h, see AutomationEventType in rcore.c */
enum : unsigned int
{
  INPUT_KEY_UP = 1,
  INPUT_KEY_DOWN = 2,
  WINDOW_CLOSE = 18,
};

/* Negative when the key goes up, and zero without any */
EM_JS(int, host_next_key, (void), { return Module.screen.keys.shift() ?? 0; });

template <>
inline constexpr auto jz::type_of<Color> = jz::as_struct(
  "raylib.Color", jz::field("r", &Color::r), jz::field("g", &Color::g),
  jz::field("b", &Color::b), jz::field("a", &Color::a));

template <>
inline constexpr auto jz::type_of<KeyboardKey> = jz::as_enum(
  "raylib.Key", jz::member("Left", KEY_LEFT), jz::member("Right", KEY_RIGHT),
  jz::member("Up", KEY_UP), jz::member("Down", KEY_DOWN),
  jz::member("Space", KEY_SPACE), jz::member("Enter", KEY_ENTER));

static jz::result<void>
init_window(int width, int height, const std::string& title)
{
  if (IsWindowReady()) {
    return jz::error("There is a window already");
  }
  if (width < 1 || height < 1 || width > 4096 || height > 4096) {
    return jz::error("The size of a window must be from 1 to 4096");
  }

  SetTraceLogLevel(LOG_ERROR);
  InitWindow(width, height, title.c_str());
  return {};
}

/* Takes one key for each frame, so that even a short press is seen */
static void
end_drawing()
{
  EndDrawing();
  int width = GetRenderWidth();
  int height = GetRenderHeight();
  std::vector<Color> pixels(static_cast<size_t>(width) * height);
  rlCopyFramebuffer(0, 0, width, height, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8,
                    pixels.data());
  host_show(pixels.data(), width, height);

  int key = host_next_key();
  if (key == KEY_ESCAPE) {
    PlayAutomationEvent({.type = WINDOW_CLOSE});
  } else if (key != 0) {
    PlayAutomationEvent({.type = key > 0 ? INPUT_KEY_DOWN : INPUT_KEY_UP,
                         .params = {abs(key)}});
  }
}

static void
draw_text(const std::string& text, int x, int y, int size, Color color)
{
  DrawText(text.c_str(), x, y, size, color);
}

/* raylib crashes without a window */
template <class... Args>
static auto
in_window(void (*function)(Args...))
{
  return [function](Args... args) -> jz::result<void> {
    if (!IsWindowReady()) {
      return jz::error("There is no window, call `initWindow` first");
    }
    function(args...);
    return {};
  };
}

bool
jazz_register_raylib(jz_vm* vm)
{
  return jz::bind(vm, "raylib.initWindow", init_window)
      && jz::bind(vm, "raylib.closeWindow", in_window(CloseWindow))
      && jz::bind(vm, "raylib.windowShouldClose", WindowShouldClose)
      && jz::bind(vm, "raylib.beginDrawing", in_window(BeginDrawing))
      && jz::bind(vm, "raylib.endDrawing", in_window(end_drawing))
      && jz::bind(vm, "raylib.clearBackground", in_window(ClearBackground))
      && jz::bind(vm, "raylib.drawRectangle", in_window(DrawRectangle))
      && jz::bind(vm, "raylib.drawCircle", in_window(DrawCircle))
      && jz::bind(vm, "raylib.drawText", in_window(draw_text))
      && jz::bind(vm, "raylib.getFrameTime", GetFrameTime)
      && jz::bind(vm, "raylib.isKeyDown",
                  [](KeyboardKey key) { return IsKeyDown(key); })
      && jz::bind(vm, "raylib.isKeyPressed",
                  [](KeyboardKey key) { return IsKeyPressed(key); })
      && jz::bind(vm, "raylib.getRandomValue", GetRandomValue);
}
