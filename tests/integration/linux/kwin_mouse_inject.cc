/**
 * @file tests/integration/linux/kwin_mouse_inject.cc
 * @brief Exercise the production ordered pointer source only inside a private compositor.
 */
#include "src/platform/linux/kwin_text.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string_view>
#include <thread>

/** @brief Replay global logical coordinates or delayed modifier/pointer chords from the harness. */
int main() {
  const char *runtime = std::getenv("XDG_RUNTIME_DIR");
  if (!runtime || std::string_view(runtime).find("/sunshine-mouse-") == std::string_view::npos) return 2;
  auto make_source = [] {
    return std::make_unique<kwin::keyboard>([](unsigned code, bool button) {
      // Observe the last-resort handoff without opening the shared uinput seat.
      std::clog << "fallback-release " << (button ? "button " : "key ") << code << std::endl;
    });
  };
  auto source = make_source();
  if (source->start() != kwin::text_result::sent) return 3;
  char type;
  double x, y;
  while (std::cin >> type >> x >> y) {
    if (type == 'e' || type == 'd') {
      if (type == 'e') source->stop();
      else source.reset();
      std::cout << "ok" << std::endl;
      continue;
    }
    if (type == 'n') {
      source = make_source();
      if (source->start() != kwin::text_result::sent) return 3;
      std::cout << "ok" << std::endl;
      continue;
    }
    if (type == 'p') {
      std::cout << (source->drain() == kwin::text_result::sent ? "ok" : "failed") << std::endl;
      continue;
    }
    auto result = kwin::text_result::failed;
    if (type == 'f') {
      for (int i = 0; i < static_cast<int>(x); ++i) {
        if (source->motion(i % 2 ? 1 : -1, 0, false) != kwin::text_result::sent) {
          return 6;
        }
      }
      if (source->motion(211, 211, true) != kwin::text_result::sent) {
        return 7;
      }
      std::cout << "ok" << std::endl;
      continue;
    }
    if (type == 'z') {
      std::cout << (source->use_fallback() ? "fallback" : "kwin") << std::endl;
      continue;
    }
    if (type == 'w' || type == 't') {
      const auto queued = type == 'w' ? source->scroll(static_cast<int>(x), y != 0) : source->text("ñ");
      std::cout << (queued == kwin::text_result::sent ? "ok" : "failed") << std::endl;
      continue;
    }
    if (type == 'x' || type == 'k' || type == 'j') {
      // Events that may fail while the compositor is stalled; the source must stay usable.
      const auto stalled = type == 'x' ? source->motion(x, y, true) : type == 'j' ? source->button(static_cast<unsigned>(x), y != 0) : source->key(static_cast<std::uint16_t>(x), y != 0);
      std::cout << (stalled == kwin::text_result::sent ? "ok" : "failed") << std::endl;
      continue;
    }
    bool plain = false;
    if (type == 'a' || type == 'r') result = source->motion(x, y, type == 'a');
    else if (type == 'b') result = source->button(static_cast<unsigned>(x), y != 0);
    else if (type == 'v' || type == 'h') result = source->scroll(static_cast<int>(x), type == 'h', [&plain] { plain = true; });
    else if (type == 'c' || type == 's') {
      result = source->key(0xA3, true);
      std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(x)));
      if (result != kwin::text_result::sent) return 4;
      if (type == 'c') {
        if (source->button(1, true) != kwin::text_result::sent) return 4;
        result = source->button(1, false);
      } else result = source->scroll(120, false);
      if (result != kwin::text_result::sent) return 4;
      std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(y)));
      result = source->key(0xA3, false);
    }
    if (result != kwin::text_result::sent && result != kwin::text_result::unavailable) return 5;
    if (source->drain() != kwin::text_result::sent) return 8;
    std::cout << (plain ? "uinput" : "ok") << std::endl;
  }
  return 0;
}
