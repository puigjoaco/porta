/**
 * @file src/platform/linux/kwin_text.cpp
 * @brief Send Unicode without application-specific Ctrl+Shift+U sequences or layout changes.
 */
#include "kwin_text.h"

#include "fake-input.h"
#include "keystate.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <deque>
#include <functional>
#include <future>
#include <iostream>
#include <sstream>

#ifdef SUNSHINE_BUILD_KWIN
  #include "src/logging.h"
#endif
#include <gio/gio.h>
#include <linux/input-event-codes.h>
#include <memory>
#include <mutex>
#include <poll.h>
#include <set>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

namespace kwin {
  namespace {
    /** @brief Even session-bus authentication has a deadline on the private executor. */
    GDBusConnection *session_bus() {
      struct request {
        bool done = false;
        GDBusConnection *connection = nullptr;
      } result;

      auto *context = g_main_context_new();
      g_main_context_push_thread_default(context);
      auto *cancel = g_cancellable_new();
      auto *timeout = g_timeout_source_new(2000);
      g_source_set_callback(timeout, [](void *data) -> gboolean {
        g_cancellable_cancel(static_cast<GCancellable *>(data));
        return G_SOURCE_REMOVE;
      },
                            cancel,
                            nullptr);
      g_source_attach(timeout, context);
      g_bus_get(G_BUS_TYPE_SESSION, cancel, [](GObject *, GAsyncResult *reply, void *data) {
        auto &value = *static_cast<request *>(data);
        value.connection = g_bus_get_finish(reply, nullptr);
        value.done = true;
      },
                &result);
      while (!result.done) {
        g_main_context_iteration(context, true);
      }
      g_source_destroy(timeout);
      g_source_unref(timeout);
      g_object_unref(cancel);
      g_main_context_pop_thread_default(context);
      g_main_context_unref(context);
      return result.connection;
    }

    /** @brief Snapshot the layout group through KWin's session D-Bus API. */
    std::optional<std::uint32_t> current_layout(GDBusConnection *bus) {
      if (!bus) {
        return std::nullopt;
      }
      GVariant *reply = g_dbus_connection_call_sync(bus, "org.kde.keyboard", "/Layouts", "org.kde.KeyboardLayouts", "getLayout", nullptr, G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, nullptr, nullptr);
      if (!reply) {
        return std::nullopt;
      }
      std::uint32_t group = 0;
      g_variant_get(reply, "(u)", &group);
      g_variant_unref(reply);
      return group;
    }

    /** @brief Restore the group after KWin's temporary keysym keymap has been removed. */
    bool restore_layout(GDBusConnection *bus, std::uint32_t group) {
      GVariant *reply = g_dbus_connection_call_sync(bus, "org.kde.keyboard", "/Layouts", "org.kde.KeyboardLayouts", "setLayout", g_variant_new("(u)", group), G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, nullptr, nullptr);
      if (!reply) {
        return false;
      }
      gboolean success = false;
      g_variant_get(reply, "(b)", &success);
      g_variant_unref(reply);
      return success;
    }

    /** @brief A private connection's protocol bindings and observed modifier states. */
    struct bindings {
      org_kde_kwin_fake_input *input = nullptr;
      org_kde_kwin_keystate *keys = nullptr;
      wl_seat *seat = nullptr;
      wl_keyboard *keyboard = nullptr;
      std::string keymap;
      unsigned states[8] {};
    };

    /** @brief Observe aggregate Caps/modifier state without reading physical input devices. */
    void key_state(void *data, org_kde_kwin_keystate *, std::uint32_t key, std::uint32_t state) {
      if (key < 8) {
        static_cast<bindings *>(data)->states[key] = state;
      }
    }

    /** @brief Retain the compositor's active keymap without reading input devices. */
    void keyboard_map(void *data, wl_keyboard *, std::uint32_t format, int fd, std::uint32_t size) {
      auto &bound = *static_cast<bindings *>(data);
      bound.keymap.clear();
      if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size > 0) {
        void *map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
          bound.keymap.assign(static_cast<const char *>(map), strnlen(static_cast<const char *>(map), size));
          munmap(map, size);
        }
      }
      close(fd);
    }

    /** @brief Find the real Caps Lock position in the active layout; never guess a physical key. */
    std::optional<unsigned> caps_position(const std::string &text, unsigned layout) {
      std::unique_ptr<xkb_context, decltype(&xkb_context_unref)> context {xkb_context_new(XKB_CONTEXT_NO_FLAGS), xkb_context_unref};
      if (!context || text.empty()) {
        return std::nullopt;
      }
      std::unique_ptr<xkb_keymap, decltype(&xkb_keymap_unref)> map {xkb_keymap_new_from_string(context.get(), text.c_str(), XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS), xkb_keymap_unref};
      if (!map) {
        return std::nullopt;
      }
      for (auto key = xkb_keymap_min_keycode(map.get()); key <= xkb_keymap_max_keycode(map.get()); ++key) {
        const xkb_keysym_t *symbols = nullptr;
        if (key >= 8 && xkb_keymap_key_get_syms_by_level(map.get(), key, layout, 0, &symbols) == 1 && symbols[0] == XKB_KEY_Caps_Lock) {
          return key - 8;
        }
      }
      return std::nullopt;
    }

    /** @brief Discover the v6 interface; older versions cannot inject arbitrary Unicode. */
    void global(void *data, wl_registry *registry, std::uint32_t id, const char *interface, std::uint32_t version) {
      auto &bound = *static_cast<bindings *>(data);
      if (std::strcmp(interface, "org_kde_kwin_fake_input") == 0 && version >= 6) {
        bound.input = static_cast<org_kde_kwin_fake_input *>(wl_registry_bind(registry, id, &org_kde_kwin_fake_input_interface, 6));
      } else if (std::strcmp(interface, "wl_seat") == 0 && !bound.seat) {
        bound.seat = static_cast<wl_seat *>(wl_registry_bind(registry, id, &wl_seat_interface, 1));
        bound.keyboard = wl_seat_get_keyboard(bound.seat);
        static constexpr wl_keyboard_listener listener {
          keyboard_map,
          [](void *, wl_keyboard *, std::uint32_t, wl_surface *, wl_array *) {
          },
          [](void *, wl_keyboard *, std::uint32_t, wl_surface *) {
          },
          [](void *, wl_keyboard *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
          },
          [](void *, wl_keyboard *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
          },
          [](void *, wl_keyboard *, std::int32_t, std::int32_t) {
          }
        };
        wl_keyboard_add_listener(bound.keyboard, &listener, &bound);
      } else if (std::strcmp(interface, "org_kde_kwin_keystate") == 0) {
        bound.keys = static_cast<org_kde_kwin_keystate *>(wl_registry_bind(registry, id, &org_kde_kwin_keystate_interface, std::min(version, 5U)));
        static constexpr org_kde_kwin_keystate_listener listener {key_state};
        org_kde_kwin_keystate_add_listener(bound.keys, &listener, &bound);
      }
    }

    /** @brief Existing bindings remain usable until destroyed; socket failure is handled before switching. */
    void removed(void *, wl_registry *, std::uint32_t) {}

    /** @brief Mark a bounded display synchronization complete. */
    void synced(void *data, wl_callback *, std::uint32_t) {
      *static_cast<bool *>(data) = true;
    }

    /** @brief Only Sunshine-owned modifiers are suspended around exact text injection. */
    bool modifier(unsigned key) {
      return key == KEY_LEFTSHIFT || key == KEY_RIGHTSHIFT || key == KEY_LEFTCTRL || key == KEY_RIGHTCTRL ||
             key == KEY_LEFTALT || key == KEY_RIGHTALT || key == KEY_LEFTMETA || key == KEY_RIGHTMETA;
    }
  }  // namespace

  int evdev_key(std::uint16_t key_code) {
    static constexpr std::pair<std::uint16_t, int> special_keys[] {
      {0x03, KEY_CANCEL},
      {0x08, KEY_BACKSPACE},
      {0x09, KEY_TAB},
      {0x0C, KEY_CLEAR},
      {0x0D, KEY_ENTER},
      {0x13, KEY_PAUSE},
      {0x15, KEY_HANGEUL},
      {0x19, KEY_HANJA},
      {0x1C, KEY_HENKAN},
      {0x1D, KEY_MUHENKAN},
      {0x10, KEY_LEFTSHIFT},
      {0xA0, KEY_LEFTSHIFT},
      {0x11, KEY_LEFTCTRL},
      {0xA2, KEY_LEFTCTRL},
      {0x12, KEY_LEFTALT},
      {0xA4, KEY_LEFTALT},
      {0x14, KEY_CAPSLOCK},
      {0x1B, KEY_ESC},
      {0x20, KEY_SPACE},
      {0x21, KEY_PAGEUP},
      {0x22, KEY_PAGEDOWN},
      {0x23, KEY_END},
      {0x24, KEY_HOME},
      {0x25, KEY_LEFT},
      {0x26, KEY_UP},
      {0x27, KEY_RIGHT},
      {0x28, KEY_DOWN},
      {0x29, KEY_SELECT},
      {0x2A, KEY_PRINT},
      {0x2B, KEY_OPEN},
      {0x2C, KEY_SYSRQ},
      {0x2D, KEY_INSERT},
      {0x2E, KEY_DELETE},
      {0x2F, KEY_HELP},
      {0x5B, KEY_LEFTMETA},
      {0x5C, KEY_RIGHTMETA},
      {0x5D, KEY_COMPOSE},
      {0x5F, KEY_SLEEP},
      {0x6A, KEY_KPASTERISK},
      {0x6B, KEY_KPPLUS},
      {0x6C, KEY_KPCOMMA},
      {0x6D, KEY_KPMINUS},
      {0x6E, KEY_KPDOT},
      {0x6F, KEY_KPSLASH},
      {0x90, KEY_NUMLOCK},
      {0x91, KEY_SCROLLLOCK},
      {0x92, KEY_KPEQUAL},
      {0xA1, KEY_RIGHTSHIFT},
      {0xA3, KEY_RIGHTCTRL},
      {0xA5, KEY_RIGHTALT},
      {0xA6, KEY_BACK},
      {0xA7, KEY_FORWARD},
      {0xA8, KEY_REFRESH},
      {0xA9, KEY_STOP},
      {0xAA, KEY_SEARCH},
      {0xAB, KEY_BOOKMARKS},
      {0xAC, KEY_HOMEPAGE},
      {0xAD, KEY_MUTE},
      {0xAE, KEY_VOLUMEDOWN},
      {0xAF, KEY_VOLUMEUP},
      {0xB0, KEY_NEXTSONG},
      {0xB1, KEY_PREVIOUSSONG},
      {0xB2, KEY_STOPCD},
      {0xB3, KEY_PLAYPAUSE},
      {0xB4, KEY_MAIL},
      {0xB5, KEY_MEDIA},
      {0xB6, KEY_PROG1},
      {0xB7, KEY_CALC},
      {0xBA, KEY_SEMICOLON},
      {0xBB, KEY_EQUAL},
      {0xBC, KEY_COMMA},
      {0xBD, KEY_MINUS},
      {0xBE, KEY_DOT},
      {0xBF, KEY_SLASH},
      {0xC0, KEY_GRAVE},
      {0xDB, KEY_LEFTBRACE},
      {0xDC, KEY_BACKSLASH},
      {0xDD, KEY_RIGHTBRACE},
      {0xDE, KEY_APOSTROPHE},
      {0xE2, KEY_102ND},
    };

    for (const auto &[vk, code] : special_keys) {
      if (vk == key_code) {
        return code;
      }
    }

    if (key_code >= 0x30 && key_code <= 0x39) {
      static constexpr std::array digit_keys {
        KEY_0,
        KEY_1,
        KEY_2,
        KEY_3,
        KEY_4,
        KEY_5,
        KEY_6,
        KEY_7,
        KEY_8,
        KEY_9,
      };
      return digit_keys[key_code - 0x30];
    }
    if (key_code >= 0x41 && key_code <= 0x5A) {
      static constexpr std::array letter_keys {
        KEY_A,
        KEY_B,
        KEY_C,
        KEY_D,
        KEY_E,
        KEY_F,
        KEY_G,
        KEY_H,
        KEY_I,
        KEY_J,
        KEY_K,
        KEY_L,
        KEY_M,
        KEY_N,
        KEY_O,
        KEY_P,
        KEY_Q,
        KEY_R,
        KEY_S,
        KEY_T,
        KEY_U,
        KEY_V,
        KEY_W,
        KEY_X,
        KEY_Y,
        KEY_Z,
      };
      return letter_keys[key_code - 0x41];
    }
    if (key_code >= 0x60 && key_code <= 0x69) {
      static constexpr std::array keypad_digit_keys {
        KEY_KP0,
        KEY_KP1,
        KEY_KP2,
        KEY_KP3,
        KEY_KP4,
        KEY_KP5,
        KEY_KP6,
        KEY_KP7,
        KEY_KP8,
        KEY_KP9,
      };
      return keypad_digit_keys[key_code - 0x60];
    }
    if (key_code >= 0x70 && key_code <= 0x87) {
      static constexpr std::array function_keys {
        KEY_F1,
        KEY_F2,
        KEY_F3,
        KEY_F4,
        KEY_F5,
        KEY_F6,
        KEY_F7,
        KEY_F8,
        KEY_F9,
        KEY_F10,
        KEY_F11,
        KEY_F12,
        KEY_F13,
        KEY_F14,
        KEY_F15,
        KEY_F16,
        KEY_F17,
        KEY_F18,
        KEY_F19,
        KEY_F20,
        KEY_F21,
        KEY_F22,
        KEY_F23,
        KEY_F24,
      };
      return function_keys[key_code - 0x70];
    }

    return -1;
  }

  /** @brief A stream-owned executor: only its thread ever touches Wayland or D-Bus. */
  struct keyboard::impl {
    using clock = std::chrono::steady_clock;
    enum class kind {
      start,
      key,
      motion,
      button,
      scroll,
      text,
      release,
      drain
    };

    struct event {
      kind type;
      double x = 0, y = 0;
      bool flag = false;
      std::string text;
      std::function<void()> plain_scroll;
      std::shared_ptr<std::promise<text_result>> completion;
      clock::time_point queued = clock::now();
    };

    std::mutex mutex;  ///< Protects only the mailbox, never held across I/O.
    std::deque<event> queue;
    std::atomic<bool> fallback {false};
    bool suspended = false;
    std::atomic<bool> overflow {false};
    std::atomic<std::uint64_t> rejected {0};
    bool closing = false;
    bool discard_on_close = false;  ///< Explicit stream end cancels work; ordinary destruction drains accepted work.
    int wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    std::function<void(unsigned, bool)> release_fallback;
    std::jthread io;

    // Everything below belongs exclusively to io.
    wl_display *display = nullptr;
    bindings bound;
    std::set<unsigned> held, buttons, release_keys, release_buttons;
    // A queued release is still our responsibility until its epoch acknowledges it.
    std::set<unsigned> possible_keys, possible_buttons;
    bool attempted = false, selected = false, recovering = false;
    unsigned epoch = 0, retries = 0;
    clock::time_point retry_at {}, pressure_since {}, last_report = clock::now(), last_failure {};
    bool needs_flush = false, pressure_warned = false, active = false, abnormal = false;
    std::uint64_t relative = 0, absolute = 0, queued_count = 0, dropped = 0;
    std::uint64_t flush_ok = 0, flush_again = 0, flush_fail = 0, barrier_count = 0, barrier_timeouts = 0;
    long barrier_max_ms = 0, pressure_max_ms = 0;
    wl_callback *barrier = nullptr;
    bool barrier_done = false;
    clock::time_point barrier_started {};
    std::function<void()> after_barrier;
    std::shared_ptr<std::promise<text_result>> barrier_completion;
    bool batch_failed = false;

    static void log(bool warn, const std::string &message) {
#ifdef SUNSHINE_BUILD_KWIN
      if (warn) {
        BOOST_LOG(warning) << message;
      } else {
        BOOST_LOG(debug) << message;
      }
#else
      std::clog << (warn ? "Warning: " : "Debug: ") << message << '\n';
#endif
    }

    void wake() {
      std::uint64_t value = 1;
      if (wake_fd < 0) {
        return;
      }
      ssize_t result;
      do {
        result = write(wake_fd, &value, sizeof(value));
      } while (result < 0 && errno == EINTR);
    }

    text_result submit(event value) {
      std::lock_guard lock {mutex};
      if (closing || wake_fd < 0 || fallback.load()) {
        return text_result::failed;
      }
      if (suspended || queue.size() >= 65536) {
        if (value.completion) {
          value.completion->set_value(text_result::failed);
        }
        if (!suspended) {
          overflow = true;
        }
        ++rejected;
        wake();
        return text_result::sent;
      }
      queue.push_back(std::move(value));
      wake();
      return text_result::sent;
    }

    text_result wait(kind type) {
      auto completion = std::make_shared<std::promise<text_result>>();
      auto result = completion->get_future();
      event value {type};
      value.completion = completion;
      if (submit(std::move(value)) != text_result::sent) {
        return text_result::failed;
      }
      return result.get();
    }

    /** @brief Capture the first failure before disposing the display, then rate-limit repeats. */
    void failure(const char *operation, int error_number = errno, short revents = 0) {
      abnormal = batch_failed = true;
      const auto now = clock::now();
      if (last_failure != clock::time_point {} && now - last_failure < std::chrono::seconds(5)) {
        return;
      }
      last_failure = now;
      const wl_interface *interface = nullptr;
      std::uint32_t object = 0;
      const int display_error = display ? wl_display_get_error(display) : 0;
      const auto protocol_error = display && display_error == EPROTO ? wl_display_get_protocol_error(display, &interface, &object) : 0;
      std::ostringstream message;
      message << "KWin input failure operation=" << operation << " errno=" << error_number
              << " display_error=" << display_error << " protocol_error=" << protocol_error
              << " interface=" << (interface ? interface->name : "none") << " object=" << object
              << " revents=" << revents << " state=" << (recovering ? "recovering" : "connected")
              << " epoch=" << epoch << " held_keys=" << held.size() << " held_buttons=" << buttons.size();
      log(true, message.str());
    }

    void pressure(bool blocked) {
      const auto now = clock::now();
      if (blocked && pressure_since == clock::time_point {}) {
        pressure_since = now;
      }
      if (pressure_since != clock::time_point {} && now - pressure_since >= std::chrono::seconds(1) && !pressure_warned) {
        log(true, "KWin input backpressure >1s epoch=" + std::to_string(epoch));
        pressure_warned = abnormal = true;
      }
      if (pressure_since != clock::time_point {}) {
        pressure_max_ms = std::max(pressure_max_ms, static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(now - pressure_since).count()));
      }
      if (!blocked) {
        pressure_since = {};
        pressure_warned = false;
      }
    }

    bool flush() {
      const int result = wl_display_flush(display);
      if (result >= 0) {
        ++flush_ok;
        needs_flush = false;
        pressure(false);
        return true;
      }
      if (errno == EAGAIN) {
        ++flush_again;
        needs_flush = true;
        pressure(true);
        return true;
      }
      ++flush_fail;
      failure("flush");
      return false;
    }

    void report() {
      const auto now = clock::now();
      pressure(needs_flush);
      if (now - last_report < std::chrono::seconds(5) || !active) {
        return;
      }
      std::size_t depth;
      long oldest = 0;
      {
        std::lock_guard lock {mutex};
        depth = queue.size();
        if (depth) {
          oldest = std::chrono::duration_cast<std::chrono::milliseconds>(now - queue.front().queued).count();
        }
      }
      std::ostringstream message;
      message << "KWin input stats relative=" << relative << " absolute=" << absolute << " submitted=" << queued_count
              << " dropped=" << (dropped + rejected.exchange(0)) << " queue=" << depth << " oldest_ms=" << oldest
              << " flush_ok=" << flush_ok << " flush_eagain=" << flush_again << " flush_fail=" << flush_fail
              << " backpressure_ms=" << (needs_flush ? std::chrono::duration_cast<std::chrono::milliseconds>(now - pressure_since).count() : 0)
              << " backpressure_max_ms=" << pressure_max_ms
              << " barriers=" << barrier_count << " barrier_max_ms=" << barrier_max_ms << " barrier_timeouts=" << barrier_timeouts
              << " epoch=" << epoch << " state=" << (fallback.load() ? "fallback" : recovering ? "recovering" :
                                                                                                 "connected")
              << " held_keys=" << held.size() << " held_buttons=" << buttons.size();
      log(abnormal || needs_flush || recovering || oldest > 1000, message.str());
      last_report = now;
      abnormal = false;
      active = depth || needs_flush || barrier || recovering || !held.empty() || !buttons.empty();
      relative = absolute = queued_count = dropped = flush_ok = flush_again = flush_fail = barrier_count = barrier_timeouts = 0;
      barrier_max_ms = pressure_max_ms = 0;
    }

    /** @brief Cancel ambiguous work. No event from a failed epoch is ever retried. */
    void discard() {
      std::deque<event> abandoned;
      {
        std::lock_guard lock {mutex};
        abandoned.swap(queue);
      }
      for (auto &value : abandoned) {
        if (value.completion) {
          value.completion->set_value(text_result::failed);
        }
        ++dropped;
      }
    }

    /** @brief Cancel a fence without executing its deferred non-release action. */
    void cancel_barrier() {
      if (barrier) {
        wl_callback_destroy(barrier);
      }
      barrier = nullptr;
      after_barrier = {};
      if (barrier_completion) {
        barrier_completion->set_value(text_result::failed);
      }
      barrier_completion.reset();
    }

    void disconnect() {
      cancel_barrier();
      if (bound.input) {
        org_kde_kwin_fake_input_destroy(bound.input);
      }
      if (bound.keys) {
        org_kde_kwin_keystate_destroy(bound.keys);
      }
      if (bound.keyboard) {
        wl_keyboard_destroy(bound.keyboard);
      }
      if (bound.seat) {
        wl_seat_destroy(bound.seat);
      }
      if (display) {
        wl_display_disconnect(display);
      }
      display = nullptr;
      bound = {};
      needs_flush = false;
      pressure(false);
    }

    void stroke(unsigned key, bool down) {
      org_kde_kwin_fake_input_keyboard_key(bound.input, key, down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
    }

    void releases() {
      for (auto key : held) {
        stroke(key, false);
      }
      for (auto button : buttons) {
        org_kde_kwin_fake_input_button(bound.input, button, WL_POINTER_BUTTON_STATE_RELEASED);
      }
      held.clear();
      buttons.clear();
    }

    void recover() {
      // Try to balance the old device if the transport can still accept writes.
      // Keep the release set as well: the compositor may have consumed only a prefix.
      release_keys.insert(possible_keys.begin(), possible_keys.end());
      release_buttons.insert(possible_buttons.begin(), possible_buttons.end());
      if (display && bound.input && !wl_display_get_error(display)) {
        releases();
        wl_display_flush(display);
      }
      held.clear();
      buttons.clear();
      possible_keys.clear();
      possible_buttons.clear();
      disconnect();
      {
        std::lock_guard lock {mutex};
        suspended = true;
      }
      discard();
      recovering = selected;
      retry_at = clock::now() + std::chrono::milliseconds(250);
      abnormal = batch_failed = true;
    }

    /** @brief Hand unacknowledged releases to the existing fallback device, never replay presses. */
    void fallback_releases() {
      if (!release_keys.empty() || !release_buttons.empty()) {
        log(true, "KWin input balancing unacknowledged releases through fallback keys=" + std::to_string(release_keys.size()) + " buttons=" + std::to_string(release_buttons.size()));
        if (release_fallback) {
          for (auto key : release_keys) {
            release_fallback(key, false);
          }
          for (auto button : release_buttons) {
            release_fallback(button, true);
          }
          release_keys.clear();
          release_buttons.clear();
        }
      }
    }

    /** @brief Bounded startup/text barrier on io, never under the producer's mutex. */
    bool sync() {
      bool done = false;
      auto *callback = wl_display_sync(display);
      if (!callback) {
        failure("sync-create");
        return false;
      }
      static constexpr wl_callback_listener listener {synced};
      wl_callback_add_listener(callback, &listener, &done);
      const auto started = clock::now();
      bool success = true;
      ++barrier_count;
      while (!done) {
        if (clock::now() - started >= std::chrono::seconds(2)) {
          ++barrier_timeouts;
          failure("sync-timeout", ETIMEDOUT);
          success = false;
          break;
        }
        if (wl_display_dispatch_pending(display) < 0) {
          failure("dispatch");
          success = false;
          break;
        }
        if (done) {
          break;
        }
        if (wl_display_prepare_read(display) != 0) {
          continue;
        }
        if (!flush()) {
          wl_display_cancel_read(display);
          success = false;
          break;
        }
        pollfd fd {wl_display_get_fd(display), short(POLLIN | (needs_flush ? POLLOUT : 0)), 0};
        const int ready = poll(&fd, 1, 100);
        if (ready < 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
          wl_display_cancel_read(display);
          if (ready < 0 && errno == EINTR) {
            continue;
          }
          failure("sync-poll", ready < 0 ? errno : 0, fd.revents);
          success = false;
          break;
        }
        if (fd.revents & POLLIN) {
          if (wl_display_read_events(display) < 0) {
            failure("sync-read");
            success = false;
            break;
          }
        } else {
          wl_display_cancel_read(display);
        }
        report();
      }
      barrier_max_ms = std::max(barrier_max_ms, static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - started).count()));
      wl_callback_destroy(callback);
      if (success) {
        possible_keys = held;
        possible_buttons = buttons;
      }
      return success;
    }

    text_result connect() {
      if (display) {
        return text_result::sent;
      }
      if (attempted && !selected) {
        return text_result::failed;
      }
      attempted = true;
      display = wl_display_connect(nullptr);
      if (!display) {
        failure("connect");
        return text_result::unavailable;
      }
      ++epoch;
      auto *registry = wl_display_get_registry(display);
      static constexpr wl_registry_listener listener {global, removed};
      wl_registry_add_listener(registry, &listener, &bound);
      const bool found = sync();
      wl_registry_destroy(registry);
      if (!found || !bound.input || !bound.keys) {
        if (found) {
          failure("interfaces", ENOTSUP);
        }
        disconnect();
        return text_result::unavailable;
      }
      org_kde_kwin_fake_input_authenticate(bound.input, "Porta", "Remote keyboard, pointer and text");
      if (!sync()) {
        disconnect();
        return text_result::failed;
      }
      // Only release transitions cross epochs; never replay presses or ambiguous input.
      for (auto key : release_keys) {
        stroke(key, false);
      }
      for (auto button : release_buttons) {
        org_kde_kwin_fake_input_button(bound.input, button, WL_POINTER_BUTTON_STATE_RELEASED);
      }
      if ((!release_keys.empty() || !release_buttons.empty()) && !sync()) {
        disconnect();
        return text_result::failed;
      }
      release_keys.clear();
      release_buttons.clear();
      selected = true;
      recovering = false;
      retries = 0;
      batch_failed = false;
      {
        std::lock_guard lock {mutex};
        suspended = false;
      }
      return text_result::sent;
    }

    /** @brief Asynchronous fence keeps uinput axes between the correct fake-input modifiers. */
    bool fence(std::function<void()> action = {}, std::shared_ptr<std::promise<text_result>> completion = {}) {
      barrier_done = false;
      barrier_started = clock::now();
      barrier = wl_display_sync(display);
      if (!barrier) {
        failure("barrier-create");
        if (completion) {
          completion->set_value(text_result::failed);
        }
        return false;
      }
      static constexpr wl_callback_listener listener {synced};
      wl_callback_add_listener(barrier, &listener, &barrier_done);
      after_barrier = std::move(action);
      barrier_completion = std::move(completion);
      ++barrier_count;
      return flush();
    }

    bool barrier_progress() {
      if (!barrier) {
        return true;
      }
      if (!barrier_done) {
        if (clock::now() - barrier_started < std::chrono::seconds(2)) {
          return true;
        }
        ++barrier_timeouts;
        failure("barrier-timeout", ETIMEDOUT);
        return false;
      }
      barrier_max_ms = std::max(barrier_max_ms, static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - barrier_started).count()));
      wl_callback_destroy(barrier);
      barrier = nullptr;
      possible_keys = held;
      possible_buttons = buttons;
      auto action = std::move(after_barrier);
      after_barrier = {};
      auto completion = std::move(barrier_completion);
      barrier_completion.reset();
      if (completion) {
        completion->set_value(batch_failed ? text_result::failed : text_result::sent);
      }
      batch_failed = false;
      if (action) {
        action();
      }
      return true;
    }

    bool inject_text(const std::string &text) {
      const auto keysyms = text_keysyms(text);
      if (!keysyms || !sync()) {
        return false;
      }
      std::unique_ptr<GDBusConnection, decltype(&g_object_unref)> bus {session_bus(), g_object_unref};
      const auto layout = current_layout(bus.get());
      if (!layout) {
        log(true, "KWin text skipped: session D-Bus/layout service unavailable or timed out");
        batch_failed = true;
        return true;  // The Wayland source and later ordered input remain usable.
      }
      org_kde_kwin_keystate_fetchStates(bound.keys);
      if (!sync()) {
        return false;
      }
      const auto caps_key = caps_position(bound.keymap, *layout);
      const bool caps = bound.states[0] == 2 && caps_key.has_value();
      for (auto key : held) {
        if (modifier(key)) {
          stroke(key, false);
        }
      }
      auto toggle_caps = [&] {
        stroke(*caps_key, true);
        stroke(*caps_key, false);
      };
      if (caps) {
        toggle_caps();
      }
      for (const auto keysym : *keysyms) {
        org_kde_kwin_fake_input_keyboard_keysym(bound.input, keysym, WL_KEYBOARD_KEY_STATE_PRESSED);
        org_kde_kwin_fake_input_keyboard_keysym(bound.input, keysym, WL_KEYBOARD_KEY_STATE_RELEASED);
      }
      const bool sent = sync();
      // Do not send further text after a failure; only balance temporarily changed state.
      if (caps) {
        toggle_caps();
      }
      const bool caps_restored = sync();
      const bool layout_restored = restore_layout(bus.get(), *layout);
      for (auto key : held) {
        stroke(key, true);
      }
      const bool keys_restored = sync();
      if (!layout_restored) {
        log(true, "KWin text failed: D-Bus layout restore unavailable or timed out");
        batch_failed = true;
      }
      return sent && caps_restored && keys_restored;
    }

    bool execute(event &value) {
      active = true;
      ++queued_count;
      switch (value.type) {
        case kind::key:
          {
            const auto key = static_cast<unsigned>(value.x);
            stroke(key, value.flag);
            if (value.flag) {
              held.insert(key);
              possible_keys.insert(key);
            } else {
              held.erase(key);
            }
            break;
          }
        case kind::motion:
          if (value.flag) {
            ++absolute;
            org_kde_kwin_fake_input_pointer_motion_absolute(bound.input, wl_fixed_from_double(value.x), wl_fixed_from_double(value.y));
          } else {
            ++relative;
            org_kde_kwin_fake_input_pointer_motion(bound.input, wl_fixed_from_double(value.x), wl_fixed_from_double(value.y));
          }
          break;
        case kind::button:
          {
            const auto button = static_cast<unsigned>(value.x);
            org_kde_kwin_fake_input_button(bound.input, button, value.flag ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
            if (value.flag) {
              buttons.insert(button);
              possible_buttons.insert(button);
            } else {
              buttons.erase(button);
            }
            break;
          }
        case kind::scroll:
          if (std::none_of(held.begin(), held.end(), modifier) && value.plain_scroll) {
            return fence(std::move(value.plain_scroll));
          }
          // KWin must first acknowledge the modifier, then the axis, before
          // processing a later modifier release (including cross-device uinput).
          return fence([this, distance = value.x, horizontal = value.flag] {
            org_kde_kwin_fake_input_axis(bound.input, horizontal ? WL_POINTER_AXIS_HORIZONTAL_SCROLL : WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_double((horizontal ? distance : -distance) / 12.0));
            if (!fence()) {
              recover();
            }
          });
        case kind::text:
          return inject_text(value.text);
        case kind::release:
          releases();
          return fence();
        case kind::drain:
          return fence({}, std::move(value.completion));
        case kind::start:
          return true;
      }
      return flush();
    }

    explicit impl(std::function<void(unsigned, bool)> release_fallback):
        release_fallback {std::move(release_fallback)} {
      if (wake_fd < 0) {
        failure("eventfd");
        fallback = true;
        return;
      }
      io = std::jthread([this] {
        run();
      });
    }

    void run() {
      while (true) {
        {
          std::lock_guard lock {mutex};
          if (closing && (discard_on_close || recovering || (queue.empty() && !barrier))) {
            break;
          }
        }
        report();
        if (overflow.exchange(false)) {
          failure("queue-overflow", ENOBUFS);
          recover();
        }
        if (recovering && clock::now() >= retry_at) {
          if (connect() != text_result::sent) {
            if (++retries >= 3) {
              log(true, "KWin input recovery exhausted after 3 attempts; using uinput for NEW events only; ambiguous queued input discarded");
              recovering = false;
              fallback = true;
              discard();
            } else {
              retry_at = clock::now() + std::chrono::seconds(1);
            }
          } else {
            log(true, "KWin input recovered and re-authenticated epoch=" + std::to_string(epoch));
          }
        }
        if (display && !barrier_progress()) {
          recover();
        }
        // Limit each batch so socket errors and deadlines cannot starve behind a flood.
        for (unsigned i = 0; i < 256 && !barrier && !recovering; ++i) {
          std::optional<event> value;
          {
            std::lock_guard lock {mutex};
            if ((!closing || !discard_on_close) && !queue.empty()) {
              value.emplace(std::move(queue.front()));
              queue.pop_front();
            }
          }
          if (!value) {
            break;
          }
          if (value->type == kind::start) {
            const auto result = connect();
            value->completion->set_value(result);
            continue;
          }
          if (!display && connect() != text_result::sent) {
            if (value->completion) {
              value->completion->set_value(text_result::failed);
            }
            ++dropped;
            continue;
          }
          if (!execute(*value)) {
            recover();
            break;
          }
        }
        pollfd fds[] {{display ? wl_display_get_fd(display) : -1, short(POLLIN | (needs_flush ? POLLOUT : 0)), 0}, {wake_fd, POLLIN, 0}};
        bool pending;
        {
          std::lock_guard lock {mutex};
          pending = !queue.empty() && !barrier && !recovering;
        }
        const int ready = poll(fds, 2, pending ? 0 : 100);
        if (ready < 0 && errno == EINTR) {
          continue;
        }
        if (fds[1].revents & POLLIN) {
          std::uint64_t value;
          while (read(wake_fd, &value, sizeof(value)) < 0 && errno == EINTR) {}
        }
        if (!display) {
          continue;
        }
        if (ready < 0 || (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
          failure("poll", ready < 0 ? errno : 0, fds[0].revents);
          recover();
          continue;
        }
        bool healthy = true;
        if (fds[0].revents & POLLIN) {
          if (wl_display_prepare_read(display) != 0) {
            healthy = wl_display_dispatch_pending(display) >= 0;
            if (!healthy) {
              failure("dispatch");
            }
          } else if (wl_display_read_events(display) < 0) {
            failure("read");
            healthy = false;
          }
          if (healthy && wl_display_dispatch_pending(display) < 0) {
            failure("dispatch");
            healthy = false;
          }
        }
        if (healthy && needs_flush && (fds[0].revents & POLLOUT)) {
          healthy = flush();
        }
        if (healthy && needs_flush && clock::now() - pressure_since > std::chrono::seconds(5)) {
          failure("backpressure-timeout", ETIMEDOUT);
          healthy = false;
        }
        if (!healthy) {
          recover();
        }
      }
      // Seal/discard first, including an in-flight scroll's deferred axis action.
      discard();
      cancel_barrier();
      release_keys.insert(possible_keys.begin(), possible_keys.end());
      release_buttons.insert(possible_buttons.begin(), possible_buttons.end());
      if (display && bound.input && !wl_display_get_error(display)) {
        for (auto key : release_keys) {
          stroke(key, false);
        }
        for (auto button : release_buttons) {
          org_kde_kwin_fake_input_button(bound.input, button, WL_POINTER_BUTTON_STATE_RELEASED);
        }
        held.clear();
        buttons.clear();
        if (sync()) {
          release_keys.clear();
          release_buttons.clear();
        } else {
          recover();
        }
      } else {
        disconnect();
      }
      for (unsigned attempt = 0; selected && attempt < 3 && (!release_keys.empty() || !release_buttons.empty()); ++attempt) {
        if (connect() == text_result::sent) {
          break;
        }
      }
      fallback_releases();
      disconnect();
    }

    /**
     * @brief Join on session end/destruction; every Wayland/D-Bus wait has a two-second deadline.
     * @param discard_pending Cancel queued stream work, or drain it during ordinary destruction.
     */
    void stop(bool discard_pending = true) {
      {
        std::lock_guard lock {mutex};
        closing = true;
        discard_on_close = discard_on_close || discard_pending;
      }
      wake();
      if (io.joinable()) {
        io.join();
      }
    }

    ~impl() {
      stop(false);
      if (wake_fd >= 0) {
        close(wake_fd);
      }
    }
  };

  keyboard::keyboard(std::function<void(unsigned, bool)> release_fallback):
      state {std::make_unique<impl>(std::move(release_fallback))} {}

  keyboard::~keyboard() = default;

  text_result keyboard::start() {
    return state->wait(impl::kind::start);
  }

  text_result keyboard::drain() {
    return state->wait(impl::kind::drain);
  }

  bool keyboard::use_fallback() const {
    return state->fallback.load();
  }

  void keyboard::release_all() {
    state->submit({impl::kind::release});
  }

  void keyboard::stop() {
    state->stop();
  }

  text_result keyboard::key(std::uint16_t virtual_key, bool pressed) {
    const int code = evdev_key(virtual_key);
    if (code < 0) {
      return text_result::failed;
    }
    return state->submit({impl::kind::key, static_cast<double>(code), 0, pressed});
  }

  text_result keyboard::motion(double x, double y, bool absolute) {
    return state->submit({impl::kind::motion, x, y, absolute});
  }

  text_result keyboard::button(unsigned button, bool pressed) {
    static constexpr unsigned codes[] {0, BTN_LEFT, BTN_MIDDLE, BTN_RIGHT, BTN_SIDE, BTN_EXTRA};
    if (button == 0 || button >= std::size(codes)) {
      return text_result::failed;
    }
    return state->submit({impl::kind::button, static_cast<double>(codes[button]), 0, pressed});
  }

  text_result keyboard::scroll(int distance, bool horizontal, std::function<void()> plain_scroll) {
    impl::event value {impl::kind::scroll, static_cast<double>(distance), 0, horizontal};
    value.plain_scroll = std::move(plain_scroll);
    return state->submit(std::move(value));
  }

  text_result keyboard::text(std::string_view text) {
    const auto keysyms = text_keysyms(text);
    if (!keysyms) {
      return text_result::failed;
    }
    if (keysyms->empty()) {
      return text_result::sent;
    }
    impl::event value {impl::kind::text};
    value.text = text;
    return state->submit(std::move(value));
  }

  text_result type_text(std::string_view text) {
    keyboard source;
    const auto started = source.start();
    if (started != text_result::sent) {
      return started;
    }
    if (source.text(text) != text_result::sent) {
      return text_result::failed;
    }
    return source.drain();
  }
}  // namespace kwin
