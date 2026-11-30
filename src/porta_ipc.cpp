/**
 * @file src/porta_ipc.cpp
 * @brief Bounded private Unix-socket transport for local host controls.
 */
#include "porta_ipc.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

namespace porta::ipc {
  namespace {
    /**
     * @brief Build a versioned error without echoing request content.
     * @param error Stable non-sensitive error code.
     * @return Failed response object.
     */
    json failure(const char *error) {
      return {{"schema_version", 1}, {"ok", false}, {"error", error}};
    }

    /**
     * @brief Validate the opaque pairing identifier format.
     * @param s Identifier to validate.
     * @return Whether the value contains exactly 32 hexadecimal digits.
     */
    bool hex_id(const std::string &s) {
      return s.size() == 32 && std::all_of(s.begin(), s.end(), [](unsigned char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
             });
    }
  }  // namespace

  dispatcher::dispatcher(handlers callbacks):
      callbacks(std::move(callbacks)) {}

  json dispatcher::request(unsigned peer_uid, const std::string &line) {
    if (peer_uid != getuid()) {
      return failure("unauthorized");
    }
    if (line.size() > 4096) {
      return failure("invalid_request");
    }
    try {
      const auto input = json::parse(line);
      if (!input.is_object()) {
        return failure("invalid_request");
      }
      const auto action = input.at("action").get<std::string>();
      json result = {{"schema_version", 1}, {"ok", true}};
      if (action == "state" || action == "pairing.list") {
        result["pairings"] = callbacks.pairings();
      }
      if (action == "state" || action == "clients.list") {
        result["clients"] = callbacks.clients();
      }
      if (action == "state" || action == "pairing.list" || action == "clients.list") {
        return result;
      }
      if (action == "pairing.approve" || action == "pairing.reject") {
        const auto id = input.at("id").get<std::string>();
        if (!hex_id(id)) {
          return failure("invalid_request");
        }
        if (action == "pairing.reject") {
          result["ok"] = callbacks.reject(id);
        } else {
          const auto pin = input.at("pin").get<std::string>();
          const auto name = input.at("name").get<std::string>();
          if (pin.size() != 4 || !std::all_of(pin.begin(), pin.end(), [](char c) {
                return c >= '0' && c <= '9';
              }) ||
              name.empty() || name.size() > 128) {
            return failure("invalid_request");
          }
          {
            std::lock_guard lock(mutex);
            const auto now = std::chrono::steady_clock::now();
            while (!attempts.empty() && now - attempts.front() >= std::chrono::minutes(1)) {
              attempts.pop_front();
            }
            if (attempts.size() >= 5) {
              return failure("rate_limited");
            }
            attempts.push_back(now);
          }
          result["ok"] = callbacks.approve(id, pin, name);
        }
      } else if (action == "clients.remove") {
        const auto id = input.at("id").get<std::string>();
        if (id.empty() || id.size() > 128) {
          return failure("invalid_request");
        }
        result["ok"] = callbacks.remove(id);
      } else if (action == "session.end") {
        callbacks.end();
      } else {
        return failure("unknown_action");
      }
      if (!result["ok"].get<bool>()) {
        result["error"] = "action_failed";
      }
      return result;
    } catch (...) {
      // Never echo parse errors: they can contain the supplied PIN.
      return failure("invalid_request");
    }
  }

  /** @brief Own the private socket, lifetime lock and bounded request workers. */
  struct server::impl {
    int listener = -1;  ///< Listening Unix socket descriptor.
    int lock = -1;  ///< Exclusive endpoint-lifetime lock descriptor.
    std::string path;  ///< Runtime socket path.
    struct stat identity {};  ///< Socket identity checked before unlinking.
    std::function<void()> shutdown;  ///< Release outstanding host pairing waiters.
    dispatcher dispatch;  ///< Request validation and shared PIN budget.
    std::array<std::jthread, 4> workers;  ///< Fixed-size bounded connection worker pool.

    /**
     * @brief Store callbacks before binding the endpoint.
     * @param callbacks Host operations and optional shutdown hook.
     */
    explicit impl(handlers callbacks):
        shutdown(callbacks.shutdown),
        dispatch(std::move(callbacks)) {}

    /** @brief Stop and join workers, then release owned descriptors and socket. */
    ~impl() {
      for (auto &worker : workers) {
        worker.request_stop();
      }
      // Release a PIN waiter before joining. The host has stopped its HTTP
      // listeners, so no new pairing state can arrive during teardown.
      if (shutdown && std::any_of(workers.begin(), workers.end(), [](const auto &worker) {
            return worker.joinable();
          })) {
        shutdown();
      }
      for (auto &worker : workers) {
        if (worker.joinable()) {
          worker.join();
        }
      }
      if (listener >= 0) {
        close(listener);
      }
      struct stat current {};
      if (identity.st_ino && lstat(path.c_str(), &current) == 0 && current.st_ino == identity.st_ino && current.st_dev == identity.st_dev) {
        unlink(path.c_str());
      }
      if (lock >= 0) {
        close(lock);
      }
    }

    /**
     * @brief Serve credential-checked connections with read/write deadlines.
     * @param stop Worker cancellation token used during shutdown.
     */
    void serve(std::stop_token stop) {
      while (!stop.stop_requested()) {
        pollfd waiting {listener, POLLIN, 0};
        if (poll(&waiting, 1, 200) <= 0) {
          continue;
        }
        const int peer = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (peer < 0) {
          continue;
        }
        ucred credentials {};
        socklen_t size = sizeof(credentials);
        if (getsockopt(peer, SOL_SOCKET, SO_PEERCRED, &credentials, &size) == 0 && size == sizeof(credentials) && credentials.uid == getuid()) {
          std::string line;
          bool complete = false;
          const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
          while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline && line.size() <= 4096) {
            pollfd readable {peer, POLLIN, 0};
            if (poll(&readable, 1, 100) <= 0) {
              continue;
            }
            char buffer[1024];
            const auto count = recv(peer, buffer, sizeof(buffer), 0);
            if (count <= 0) {
              break;
            }
            line.append(buffer, count);
            const auto end = line.find('\n');
            if (end != std::string::npos) {
              complete = end == line.size() - 1;
              line.resize(end);
              break;
            }
          }
          auto response = (complete ? dispatch.request(credentials.uid, line) : failure("invalid_request")).dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
          if (response.size() > max_response_size) {
            response = failure("response_too_large").dump() + "\n";
          }
          // A nonreading peer cannot block shutdown or grow a response queue.
          size_t sent = 0;
          const auto write_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
          while (sent < response.size() && !stop.stop_requested() && std::chrono::steady_clock::now() < write_deadline) {
            const auto count = send(peer, response.data() + sent, response.size() - sent, MSG_NOSIGNAL);
            if (count > 0) {
              sent += count;
            } else if (count < 0 && (errno == EAGAIN || errno == EINTR)) {
              pollfd writable {peer, POLLOUT, 0};
              poll(&writable, 1, 100);
            } else {
              break;
            }
          }
        }
        close(peer);
      }
    }
  };

  server::server(const std::string &runtime, handlers callbacks):
      state(std::make_unique<impl>(std::move(callbacks))) {
    struct stat directory {};
    // Runtime directories must satisfy the XDG private-directory contract.
    const auto dir = open(runtime.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    const bool private_dir = dir >= 0 && fstat(dir, &directory) == 0 && directory.st_uid == getuid() && (directory.st_mode & 0777) == 0700;
    if (dir >= 0) {
      close(dir);
    }
    if (!private_dir) {
      throw std::runtime_error("Private Porta runtime directory unavailable");
    }
    state->path = (std::filesystem::path(runtime) / "porta-host.sock").string();
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    if (state->path.size() >= sizeof(address.sun_path)) {
      throw std::runtime_error("Porta socket path too long");
    }
    std::strcpy(address.sun_path, state->path.c_str());
    const auto lockpath = state->path + ".lock";
    state->lock = open(lockpath.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    struct stat lockstat {};
    if (state->lock < 0 || fstat(state->lock, &lockstat) != 0 || !S_ISREG(lockstat.st_mode) || lockstat.st_uid != getuid() || lockstat.st_nlink != 1 || (lockstat.st_mode & 0777) != 0600 || flock(state->lock, LOCK_EX | LOCK_NB) != 0) {
      throw std::runtime_error("Porta socket already owned or unsafe");
    }
    struct stat stale {};
    if (lstat(state->path.c_str(), &stale) == 0) {
      if (!S_ISSOCK(stale.st_mode) || stale.st_uid != getuid()) {
        throw std::runtime_error("Unsafe Porta socket path");
      }
      const auto probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
      if (probe < 0) {
        throw std::runtime_error("Porta socket probe failed");
      }
      const auto connected = connect(probe, reinterpret_cast<sockaddr *>(&address), sizeof(address));
      const auto error = errno;
      close(probe);
      if (connected == 0 || error != ECONNREFUSED) {
        throw std::runtime_error("Porta socket already in use");
      }
      if (unlink(state->path.c_str()) != 0) {
        throw std::runtime_error("Stale Porta socket removal failed");
      }
    } else if (errno != ENOENT) {
      throw std::runtime_error("Porta socket path unavailable");
    }
    state->listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (state->listener < 0 || bind(state->listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
      throw std::runtime_error("Porta socket bind failed");
    }
    // The process/service umask is not assumed. No request is accepted until mode is fixed.
    if (lstat(state->path.c_str(), &state->identity) != 0 || chmod(state->path.c_str(), 0600) != 0 || listen(state->listener, 8) != 0) {
      throw std::runtime_error("Porta socket setup failed");
    }
    for (auto &worker : state->workers) {
      worker = std::jthread([this](std::stop_token stop) {
        state->serve(stop);
      });
    }
  }

  server::~server() = default;
}  // namespace porta::ipc
