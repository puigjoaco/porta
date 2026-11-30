/**
 * @file src/porta_ipc.h
 * @brief Private own-user IPC for Porta host controls.
 */
#pragma once

#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>

/** @brief Private local host-control transport and request dispatch. */
namespace porta::ipc {
  constexpr std::size_t max_response_size = 65536;  ///< Maximum response bytes including newline, shared with hostctl.
  using json = nlohmann::json;  ///< JSON values exchanged with the local helper.

  /** @brief Host operations supplied to the private IPC dispatcher. */
  struct handlers {
    std::function<json()> pairings;  ///< List pending pairing requests.
    std::function<json()> clients;  ///< List linked clients without certificates.
    std::function<bool(const std::string &, const std::string &, const std::string &)> approve;  ///< Approve pairing by identifier, PIN and name.
    std::function<bool(const std::string &)> reject;  ///< Reject a pending pairing identifier.
    std::function<bool(const std::string &)> remove;  ///< Remove a linked client by UUID.
    std::function<void()> end;  ///< Terminate incoming streaming sessions.
    std::function<void()> shutdown = {};  ///< Release outstanding pairing waiters before teardown.
  };

  /** @brief Dispatch bounded own-user requests with a PIN budget shared across connections. */
  class dispatcher {
  public:
    /**
     * @brief Construct the shared request dispatcher.
     * @param callbacks Host operations invoked for valid requests.
     */
    explicit dispatcher(handlers callbacks);
    /**
     * @brief Validate credentials and dispatch one bounded JSON request.
     * @param peer_uid Operating-system authenticated peer UID.
     * @param line Request JSON without the terminating newline.
     * @return Versioned result or non-sensitive error object.
     */
    json request(unsigned peer_uid, const std::string &line);

  private:
    handlers callbacks;  ///< Host operations for accepted requests.
    std::mutex mutex;  ///< Protects the shared PIN-attempt budget.
    std::deque<std::chrono::steady_clock::time_point> attempts;  ///< PIN attempts within the last minute.
  };

  /** @brief Linux own-user endpoint that fails closed without a public fallback. */
  class server {
  public:
    /**
     * @brief Bind a private runtime socket and start bounded request workers.
     * @param runtime Existing private own-user XDG runtime directory.
     * @param callbacks Host operations invoked by the shared dispatcher.
     * @throws std::runtime_error When ownership, permissions or socket setup are unsafe.
     */
    server(const std::string &runtime, handlers callbacks);
    /** @brief Stop workers, release waiters and remove only the owned socket. */
    ~server();
    /** @brief Prevent copying the socket and worker ownership. */
    server(const server &) = delete;
    /**
     * @brief Prevent assigning socket and worker ownership.
     * @return Assignment is unavailable.
     */
    server &operator=(const server &) = delete;

  private:
    struct impl;  ///< Linux descriptors, identity and request workers.
    std::unique_ptr<impl> state;  ///< Sole owner of the active endpoint implementation.
  };
}  // namespace porta::ipc
