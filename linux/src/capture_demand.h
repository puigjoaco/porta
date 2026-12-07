/**
 * @file src/capture_demand.h
 * @brief Private capture demand v1: pause reverse capture while no host app consumes it.
 */
#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

namespace capture_demand {
  constexpr uint16_t packet_type = 0x5509;  ///< Encrypted, reliable host-to-client control extension.
  using clock = std::chrono::steady_clock;  ///< Monotonic decision clock.

  /** @brief Reverse capture selected by a demand message. */
  enum class kind_e : uint8_t {
    microphone = 0,  ///< Microphone v1/v2 (0x5505).
    camera = 1,  ///< Camera v1 (0x5506).
  };

  /**
   * @brief Build the four-byte v1 body.
   * @param kind Capture to pause or resume.
   * @param wanted True to resume sending, false to pause.
   * @return Version, kind, wanted and a zero reserved byte.
   */
  inline std::array<char, 4> payload(kind_e kind, bool wanted) {
    return {1, char(kind), char(wanted ? 1 : 0), 0};
  }

  /**
   * @brief Decide when to tell one client capture to pause or resume. Caller serializes.
   *
   * Nothing is sent until consumer presence is known and the client has shown,
   * by sending data or negotiating automatic camera capture, that it is armed.
   * A legacy arm re-sends the current state because legacy transport resets on
   * STOP. Automatic camera STOP releases the producer without disarming demand.
   * Resume is immediate; pause waits for a hangover after the last
   * consumer leaves, so a brief reopen never pays a resume.
   */
  class gate_t {
  public:
    /**
     * @param hangover Time to keep sending after the last consumer leaves.
     * @param stop_acknowledges_pause The client answers a pause with a STOP (microphone),
     *        so a STOP while paused keeps capture armed for the next resume.
     */
    explicit gate_t(std::chrono::milliseconds hangover, bool stop_acknowledges_pause = false):
        hangover(hangover),
        stop_acknowledges_pause(stop_acknowledges_pause) {}

    /**
     * @brief Arm an automatic camera at negotiation, independently of frames.
     * STOP releases its producer but cannot cancel future consumer demand.
     */
    void negotiate() {
      negotiated = true;
      armed = true;
      force = true;
    }

    /**
     * @brief Record whether any host application consumes the device.
     * @param active True while at least one consumer is attached.
     * @param now Monotonic time of the observation.
     */
    void consumers(bool active, clock::time_point now) {
      if (active) {
        desired = true;
        idle_since.reset();
      } else if (!known) {
        desired = false;  // Nobody ever consumed it; no hangover is needed.
      } else if (consuming && !idle_since) {
        idle_since = now;
      }
      consuming = active;
      known = true;
    }

    /**
     * @brief Record client data or STOP arrival.
     * @param stop True for an explicit STOP.
     * @param now Monotonic arrival time.
     */
    void data(bool stop, clock::time_point now) {
      if (stop) {
        // A paused microphone's STOP is its acknowledgement, not a mute. Treating
        // a real mute while paused as armed only costs a harmless later resume.
        if (!negotiated && !(stop_acknowledges_pause && armed && sent == false)) {
          armed = false;
        }
        return;
      }
      if (!armed) {
        armed = true;
        force = true;
      } else if (sent == false && now - sent_at >= std::chrono::seconds(1)) {
        // Data while paused: a message raced a re-arm. Repeat, at most once a second.
        force = true;
      }
    }

    /**
     * @brief Get a state change to send, if any.
     * @param now Monotonic time.
     * @param can_pause False holds a pause (never a resume) until the device is discoverable.
     * @return True to resume, false to pause, or no value when nothing should be sent.
     */
    std::optional<bool> take(clock::time_point now, bool can_pause = true) {
      if (idle_since && now - *idle_since >= hangover) {
        desired = false;
        idle_since.reset();
      }
      if (!known || !armed || (!force && sent == desired) || (!desired && !can_pause)) {
        return std::nullopt;
      }
      force = false;
      sent = desired;
      sent_at = now;
      return desired;
    }

    /** @return True when the client has armed capture since the last STOP. */
    bool is_armed() const {
      return armed;
    }

    /** @return True after a pause was sent, until demand resumes. */
    bool is_paused() const {
      return sent == false;
    }

    /** @return True once consumer presence has been observed. */
    bool is_known() const {
      return known;
    }

  private:
    std::chrono::milliseconds hangover;  ///< Delay before pausing an idle capture.
    bool stop_acknowledges_pause;  ///< Client sends STOP when paused.
    std::optional<clock::time_point> idle_since;  ///< Last consumer left at this time.
    std::optional<bool> sent;  ///< Last state sent since the last arm.
    clock::time_point sent_at {};  ///< Time of the last message.
    bool desired = true;  ///< Wanted state after hangover.
    bool consuming = false;  ///< Raw consumer presence.
    bool known = false;  ///< Consumer presence has been observed.
    bool negotiated = false;  ///< Session capability keeps automatic capture armed across STOP.
    bool armed = false;  ///< Client data seen since creation or the last STOP.
    bool force = false;  ///< Send the current state even if unchanged.
  };
}  // namespace capture_demand
