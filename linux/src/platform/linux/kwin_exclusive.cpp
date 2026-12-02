/**
 * @file src/platform/linux/kwin_exclusive.cpp
 * @brief Exclusive KWin output lease and crash-guardian communication.
 */
#include "kwin_exclusive.h"

#include "src/globals.h"
#include "src/input.h"
#include "src/logging.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

/** @brief Process environment inherited by the independent recovery guardian. */
extern char **environ;

using namespace std::chrono_literals;

namespace kwin {
  exclusive_t &exclusive_t::instance() {
    static exclusive_t lease;
    return lease;
  }

  exclusive_t::exclusive_t():
      worker([this] {
        run();
      }) {}

  exclusive_t::~exclusive_t() {
    {
      std::lock_guard lock(mutex);
      stopping = true;
      changed.notify_all();
    }
    worker.join();
    disconnect();
  }

  bool exclusive_t::request(const std::string &command, std::chrono::milliseconds timeout) {
    // A dead desktop cannot recover until a later stream/startup. In particular,
    // do not respawn Python while systemd is terminating the session bus.
    if (recovery_deferred || (channel < 0 && mail::man && mail::man->event<bool>(mail::shutdown)->peek())) {
      return false;
    }
#ifdef SUNSHINE_TESTS
    if (channel < 0 && test_channel) {
      channel = test_channel();
    }
#endif
    if (channel < 0) {
      int sockets[2];
      if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) < 0) {
        return false;
      }
      posix_spawn_file_actions_t actions;
      posix_spawn_file_actions_init(&actions);
      posix_spawn_file_actions_adddup2(&actions, sockets[1], STDIN_FILENO);
      posix_spawn_file_actions_adddup2(&actions, sockets[1], STDOUT_FILENO);
      // Do not inherit Sunshine sockets (including a client or Wayland socket).
      posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1);
      char python[] = "/usr/bin/python3";
      char script[] = SUNSHINE_ASSETS_DIR "/kwin-exclusive.py";
      char watch[] = "watch";
      char *args[] = {python, script, watch, nullptr};
      pid_t pid;
      auto error = posix_spawn(&pid, python, &actions, nullptr, args, environ);
      posix_spawn_file_actions_destroy(&actions);
      close(sockets[1]);
      if (error) {
        close(sockets[0]);
        return false;
      }
      channel = sockets[0];
      guardian = pid;
    }
    const auto end = std::chrono::steady_clock::now() + timeout;
    auto envelope = nlohmann::json::parse(command);
    envelope["request_id"] = ++request_id;
    auto message = envelope.dump() + "\n";
    size_t offset = 0;
    while (offset < message.size()) {
      auto sent = send(channel, message.data() + offset, message.size() - offset, MSG_NOSIGNAL | MSG_DONTWAIT);
      if (sent > 0) {
        offset += sent;
      } else if (sent < 0 && (errno == EAGAIN || errno == EINTR) && std::chrono::steady_clock::now() < end) {
        pollfd fd {channel, POLLOUT, 0};
        poll(&fd, 1, 100);
      } else {
        return false;
      }
    }
    auto &reply = response_buffer;
    while (std::chrono::steady_clock::now() < end) {
      pollfd fd {channel, POLLIN, 0};
      if (poll(&fd, 1, 100) <= 0) {
        continue;
      }
      char byte;
      if (recv(channel, &byte, 1, MSG_DONTWAIT) != 1) {
        return false;
      }
      if (byte == '\n') {
        auto response = nlohmann::json::parse(std::exchange(reply, {}), nullptr, false);
        if (response.is_object() && response.value("request_id", uint64_t(0)) != request_id) {
          reply.clear();
          continue;
        }
        cursor.reset();
        if (response.is_object() && response.contains("pointer") && response["pointer"].is_object()) {
          const auto &p = response["pointer"];
          if (p.contains("x") && p.contains("y") && p.contains("width") && p.contains("height") &&
              p["x"].is_number() && p["y"].is_number() && p["width"].is_number() && p["height"].is_number()) {
            cursor = std::array<float, 4> {p["x"].get<float>(), p["y"].get<float>(), p["width"].get<float>(), p["height"].get<float>()};
          }
        }
        if (response.is_object() && response.value("session_closing", false)) {
          recovery_deferred = true;
          desktop_closing = true;
        }
        return response.is_object() && response.value("ok", false);
      }
      reply += byte;
      if (reply.size() > 4096) {
        return false;
      }
    }
    return false;
  }

  bool exclusive_t::resize(const void *identity, const std::string &name) {
    std::scoped_lock lock(mutex, io_mutex);
    if (active != identity || stopping || immediate_restore || channel < 0) {
      return false;
    }
    return request(nlohmann::json {{"action", "resize"}, {"output", name}}.dump(), 1200ms);
  }

  void exclusive_t::disconnect() {
    // EOF restores effects too, including when display setup falls back to KMS.
    effects_active = false;
    if (stream_sessions && effects_enabled && !recovery_deferred) {
      effects_dirty = true;
    }
    response_buffer.clear();
    if (channel >= 0) {
      close(channel);  // EOF asks the guardian to restore even after a timeout.
      channel = -1;
    }
    if (guardian > 0) {
      const auto end = std::chrono::steady_clock::now() + 40s;
      int status;
      while (waitpid(guardian, &status, WNOHANG) == 0 && std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(20ms);
      }
      // Never kill a helper that may still be recovering the desk.
      guardian = -1;
    }
  }

  bool exclusive_t::begin(const void *identity, const std::string &name) {
    std::scoped_lock lock(mutex, io_mutex);
    if ((active && active != identity) || stopping) {
      return false;
    }
    if (!request(nlohmann::json {{"action", "enter"}, {"output", name}}.dump())) {
      BOOST_LOG(error) << "[kwingrab] Exclusive mode failed; restoring before capture fallback";
      disconnect();
      active = nullptr;
      parked.reset();
      changed.notify_all();
      return false;
    }
    // The retained or newly created output is now primary and owns the windows.
    active = identity;
    parked.reset();
    changed.notify_all();
    return true;
  }

  bool exclusive_t::prepare(const void *identity) {
    std::scoped_lock lock(mutex, io_mutex);
    if (active || parked || stopping) {
      return false;
    }
    // A genuinely new capture may recover retained work once. The old active
    // capture and its teardown never clear this latch after a guardian failure.
    const bool was_deferred = recovery_deferred;
    recovery_deferred = desktop_closing;
    if (!request(R"({"action":"prepare"})")) {
      disconnect();
      return false;
    }
    active = identity;
    immediate_restore = false;
    if (was_deferred && !recovery_deferred && stream_sessions) {
      // A new stream may have woken the worker before this preparation cleared
      // the old recovery latch. Reconcile the policy that was consumed there.
      effects_dirty = true;
      changed.notify_all();
    }
    return true;
  }

  std::shared_ptr<void> exclusive_t::resume() {
    std::lock_guard lock(mutex);
    if (active || stopping || !parked) {
      return nullptr;
    }
    immediate_restore = false;
    active = parked.get();
    auto output = std::move(parked);
    changed.notify_all();
    return output;
  }

  void exclusive_t::finish(std::shared_ptr<void> output, int delay) {
    std::unique_lock io_lock(io_mutex, std::defer_lock);
    std::unique_lock lock(mutex);
    // A capture that owns nothing (e.g. after a failed begin()) must not wait
    // for an in-flight guardian request.
    if (output.get() != active) {
      return;
    }
    if (delay == 0 && !immediate_restore) {
      // Startup failure still restores synchronously. Never wait for guardian
      // serialization while holding the mutex needed by normal teardown.
      lock.unlock();
      std::lock(lock, io_lock);
      if (output.get() != active) {
        return;
      }
    }
    active = nullptr;
    parked = std::move(output);
    const bool synchronous = delay == 0 && !immediate_restore;
    delay = immediate_restore ? 0 : delay;
    BOOST_LOG(info) << "[kwingrab] Exclusive capture teardown; reconnect grace=" << delay << "s";
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(delay);
    // A normal disconnect wakes the joined lease worker immediately. Recovery
    // must not block the capture destructor under the session's hang watchdog.
    if (synchronous) {
      restore();
    }
    changed.notify_all();
  }

  void exclusive_t::session_stopping(bool rotation) {
    std::lock_guard lock(mutex);
    immediate_restore = !rotation;
    if (parked && immediate_restore) {
      deadline = std::chrono::steady_clock::now();
      changed.notify_all();
    }
  }

  void exclusive_t::stream_started(bool reduce_effects) {
    // Encoder probes never call this; non-Wayland hosts need no KWin guardian.
    if (!std::getenv("WAYLAND_DISPLAY")) {
      return;
    }
    if (stream_sessions.fetch_add(1) == 0) {
      effects_enabled = reduce_effects;
      // Even an opted-out stream must recover a previous process's stale record.
      effects_dirty = true;
      changed.notify_all();
    }
  }

  void exclusive_t::stream_stopped() {
    auto count = stream_sessions.load();
    while (count && !stream_sessions.compare_exchange_weak(count, count - 1)) {}
    if (count == 1 && effects_enabled) {
      effects_dirty = true;
      changed.notify_all();
    }
  }

  void exclusive_t::restore() {
    const auto started = std::chrono::steady_clock::now();
    // Remove the virtual wl_output after physical scanouts return, before final
    // window configures. Chromium may otherwise retain its phone work-area bound.
    const bool outputs_restored = request(R"({"action":"restore-outputs"})");
    parked.reset();
    if (!outputs_restored || !request(R"({"action":"restore"})")) {
      recovery_deferred = true;
      BOOST_LOG(warning) << "[kwingrab] Exclusive restore deferred; saved snapshot retained for next startup";
      disconnect();
    }
    parked.reset();
    if (cursor) {
      const auto [x, y, width, height] = *cursor;
      input::position_cursor({0, 0, static_cast<int>(width), static_cast<int>(height), static_cast<int>(width), static_cast<int>(height)}, x, y);
      cursor.reset();
    }
    BOOST_LOG(info) << "[kwingrab] Exclusive desktop recovery finished in "
                    << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count() << "ms";
  }

  void exclusive_t::run() {
    std::unique_lock io_lock(io_mutex, std::defer_lock);
    std::unique_lock lock(mutex, std::defer_lock);
    std::lock(lock, io_lock);
    bool effects_failed = false;
    while (!stopping) {
      if (effects_dirty.exchange(false) && !recovery_deferred) {
        const auto sessions = stream_sessions.load();
        const auto enabled = effects_enabled.load();
        effects_active = sessions && enabled;
        // Keep guardian requests serialized, but leave quick capture teardown
        // state changes available even if the guardian stalls for its timeout.
        lock.unlock();
        const bool applied = request(nlohmann::json {{"action", "effects"}, {"sessions", sessions}, {"enabled", enabled}}.dump());
        lock.lock();
        if (!applied) {
          if (!effects_failed) {
            BOOST_LOG(warning) << "[kwingrab] Runtime effect policy incomplete; guardian retains recovery data";
          }
          effects_active = false;
          pollfd fd {channel, POLLIN, 0};
          if (!active && !parked && channel >= 0 && poll(&fd, 1, 0) > 0 && (fd.revents & (POLLHUP | POLLERR))) {
            recovery_deferred = true;
          }
          if (!active && !parked) {
            lock.unlock();
            disconnect();
            lock.lock();
          }
        }
        effects_failed = !applied;
      }
      io_lock.unlock();
      if (!parked) {
        changed.wait_for(lock, 250ms);
      } else {
        changed.wait_until(lock, std::min(deadline, std::chrono::steady_clock::now() + 250ms));
      }
      lock.unlock();
      std::lock(lock, io_lock);
      if (parked && std::chrono::steady_clock::now() >= deadline) {
        restore();
      }
      if (!recovery_deferred && (active || parked || effects_active) && channel >= 0) {
        pollfd fd {channel, POLLIN, 0};
        if (poll(&fd, 1, 0) > 0 && (fd.revents & (POLLHUP | POLLERR))) {
          BOOST_LOG(error) << "[kwingrab] Exclusive guardian exited; recovering the saved desk immediately";
          // The active capture may remain alive until shutdown drains it. A
          // failed recovery must not turn that borrowed identity into a retry loop.
          disconnect();
          restore();
        }
      }
    }
    if (parked || active) {
      restore();
    }
    if (effects_active) {
      lock.unlock();
      request(R"({"action":"effects","sessions":0,"enabled":true})");
    }
  }
}  // namespace kwin
