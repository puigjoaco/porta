/**
 * @file src/control_peer_drain.h
 * @brief Bounded, nonblocking ENet close after a reliable termination message.
 */
#pragma once

// standard includes
#include <chrono>
#include <optional>

// lib includes
#include <enet/enet.h>

namespace stream {
  /**
   * @brief Retain a failed session's peer while ENet delivers its termination message.
   */
  class control_peer_drain_t {
  public:
    /**
     * @brief Request disconnection once all reliable outgoing messages are acknowledged.
     * @param peer Connected peer with a queued termination message.
     * @param now Current monotonic time.
     */
    void start(ENetPeer *peer, std::chrono::steady_clock::time_point now) {
      deadline = now + std::chrono::milliseconds(250);
      enet_peer_disconnect_later(peer, 0);
    }

    /**
     * @brief Check whether the control loop should keep servicing this peer.
     * @param peer Session peer, or nullptr if none connected.
     * @param now Current monotonic time.
     * @return True until disconnection completes or the bounded drain expires.
     */
    bool pending(const ENetPeer *peer, std::chrono::steady_clock::time_point now) const {
      return deadline && now < *deadline && peer &&
             peer->state != ENET_PEER_STATE_DISCONNECTED && peer->state != ENET_PEER_STATE_ZOMBIE;
    }

  private:
    std::optional<std::chrono::steady_clock::time_point> deadline;  ///< Maximum time to retain a failed session's peer.
  };
}  // namespace stream
