/**
 * @file src/platform/linux/kwin_exclusive.h
 * @brief Retain the exclusive output across reconnects and supervise recovery.
 */
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#ifdef SUNSHINE_TESTS
  #include <functional>
#endif
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace kwin {
  /**
   * @brief Process-wide output lease and all-client effects with a crash guardian.
   */
  class exclusive_t {
  public:
    /**
     * @brief Get the lease whose destructor restores immediately on normal exit.
     * @return Process-wide exclusive-output lease.
     */
    static exclusive_t &instance();
    /** @brief Restore and join the grace worker before disconnecting the guardian. */
    ~exclusive_t();
    /**
     * @brief Persist the original desktop before creating a virtual output.
     * @param identity Address of the new capture's screencast object.
     * @return True after a durable output and window snapshot.
     */
    bool prepare(const void *identity);
    /**
     * @brief Activate a configured output, preserving a pending original snapshot.
     * @param identity Address of the capture's screencast object.
     * @param name Owned output name.
     * @return True after the guardian verifies the sole enabled output.
     */
    bool begin(const void *identity, const std::string &name);
    /** @brief Refit the active output's layout without replacing its recovery snapshot. */
    bool resize(const void *identity, const std::string &name);
    /**
     * @brief Claim the parked output before its deadline, cancelling the timer.
     * @return Retained screencast output, or null if no parked output can be claimed.
     */
    std::shared_ptr<void> resume();
    /**
     * @brief Transfer output ownership to the reconnect grace worker.
     * @param output Screencast to keep alive until replacement or restoration.
     * @param delay Seconds of grace; zero restores synchronously on startup failure.
     */
    void finish(std::shared_ptr<void> output, int delay);
    /**
     * @brief Choose immediate teardown unless the ending stream requested a rotation reconnect.
     * @param rotation True only for an authenticated, unexpired rotation hint.
     */
    void session_stopping(bool rotation);
    /**
     * @brief Count every active stream independently of its client or capture backend.
     * @param reduce_effects Whether the host enables runtime effect reduction.
     */
    void stream_started(bool reduce_effects);
    /** @brief Release one stream; the joined worker restores effects after the last. */
    void stream_stopped();

  private:
#ifdef SUNSHINE_TESTS
    friend class exclusive_test_peer;
    std::function<int()> test_channel;  ///< Supplies isolated socket guardians in native regression tests.
#endif
    /** @brief Start the joined grace worker without changing any output. */
    exclusive_t();
    /** @brief Start the guardian and exchange a bounded JSON request; caller holds io_mutex. */
    bool request(const std::string &command, std::chrono::milliseconds timeout = std::chrono::seconds(40));
    /** @brief Close/reap with I/O serialized and reconcile effects after EOF recovery. */
    void disconnect();
    /** @brief Restore the desk before releasing the parked output; caller holds both mutexes. */
    void restore();
    /** @brief Process reconnect deadlines and recover a lost guardian. */
    void run();

    std::mutex mutex;  ///< Serializes capture handoffs and the grace deadline.
    std::mutex io_mutex;  ///< Serializes guardian/channel/cursor access independently of quick teardown.
    std::condition_variable changed;  ///< Wakes the grace worker on reconnect or exit.
    std::shared_ptr<void> parked;  ///< Keeps the old virtual output alive while disconnected.
    const void *active = nullptr;  ///< Borrowed identity of the actual capture owner.
    std::chrono::steady_clock::time_point deadline;  ///< Pending restore deadline.
    bool immediate_restore = false;  ///< Ordinary session ends bypass capture-reinit grace.
    bool stopping = false;  ///< Requests immediate exit restoration.
    std::atomic_uint stream_sessions = 0;  ///< Effect ownership spans all concurrent streams.
    std::atomic_bool effects_enabled = false;  ///< Host policy captured when the first stream starts.
    bool effects_active = false;  ///< An effect request may own a durable recovery record.
    std::atomic_bool effects_dirty = false;  ///< Reconcile without blocking stream teardown on D-Bus.
    bool desktop_closing = false;  ///< A terminal guardian reply forbids new helpers in this desktop session.
    bool recovery_deferred = false;  ///< Failed recovery waits for a new capture/startup, never a 250ms respawn loop.
    int channel = -1;  ///< Private guardian lifeline; EOF means immediate restore.
    int guardian = -1;  ///< Child PID for bounded reaping.
    uint64_t request_id = 0;  ///< Correlates replies after a bounded resize request times out.
    std::string response_buffer;  ///< Retains a partial reply across bounded request timeouts.
    std::optional<std::array<float, 4>> cursor;  ///< Physical recovery position and desktop bounds, if needed.
    std::thread worker;  ///< Grace-period timer; no detached Sunshine thread.
  };
}  // namespace kwin
