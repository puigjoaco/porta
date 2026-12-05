/**
 * @file src/static_idle.h
 * @brief Decide when repeat encodes of an unchanged screen stop improving it.
 */
#pragma once

// standard includes
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace video {

  /**
   * @brief Tracks quality refinement of an unchanged image across repeat encodes.
   *
   * With an unchanged capture, the encoder loop re-encodes the last image at the
   * minimum frame rate. Under CBR the first frames after a change refine the
   * picture (frame QP falls). Once QP stops falling and the repeat frame size has
   * flattened, further repeats only re-spend a constant noise floor (NVENC CBR on a
   * static 2880x1800 desktop: about 14 KB per repeat at 80 Mbps AV1, the full 41.7 KB
   * budget for H.264 at 20 Mbps) without visible change. Measured on NVENC
   * AV1/HEVC/H.264, the picture at this point is within 0.01 dB PSNR of the
   * converged picture.
   *
   * Encoders that do not report a frame QP never become idle, so they keep the
   * existing repeat behavior.
   */
  class static_idle_t {
  public:
    static constexpr int window = 6;  ///< Repeats per size-comparison window.

    /**
     * @brief Delay before the next verbatim replay of the final frame while idle.
     *
     * The client cannot notice a final frame it never received. Replays keep
     * arriving for as long as the screen stays unchanged, so after a Wi-Fi outage
     * that swallowed a whole change the next replay shows the frame-number gap
     * and the client requests recovery. Clients that have the frame drop them.
     *
     * @param replays Replays already sent since the stream went idle.
     * @return Time from going idle (first) or from the previous replay.
     */
    static std::chrono::milliseconds replay_gap(int replays) {
      using namespace std::chrono_literals;
      return replays == 0 ? 100ms : replays == 1 ? 900ms : 2000ms;
    }

    /**
     * @brief Start over: new image, IDR or reference invalidation.
     */
    void reset() {
      best_qp.reset();
      stable = 0;
      count = 0;
      idle_ = false;
    }

    /**
     * @brief Record one encoded frame.
     *
     * @param repeat True when the frame re-encodes the unchanged image as a normal frame.
     * @param qp Encoder-reported frame QP, if any.
     * @param bytes Encoded frame size.
     */
    void encoded(bool repeat, std::optional<int> qp, std::size_t bytes) {
      if (!repeat) {
        reset();
        best_qp = qp;
        return;
      }
      if (!qp) {
        // No quality signal: keep repeating.
        reset();
        return;
      }
      if (!best_qp || *qp < *best_qp) {
        best_qp = qp;
        stable = 0;
        count = 0;
        idle_ = false;
        return;
      }
      ++stable;
      sizes[count++ % sizes.size()] = bytes;
      if (stable < 2 * window) {
        return;
      }
      // The ring holds the last 2*window repeat sizes, all after the last QP drop.
      std::uint64_t older = 0;
      std::uint64_t newer = 0;
      for (int i = 0; i < window; ++i) {
        older += sizes[(count + i) % sizes.size()];
        newer += sizes[(count + window + i) % sizes.size()];
      }
      // Refinement at a constant QP still shrinks repeat frames; wait until the
      // size has flattened (newer window at least 90% of the older one).
      idle_ = newer * 10 >= older * 9;
    }

    /**
     * @brief Whether further repeats of the unchanged image can be skipped.
     *
     * @return True once refinement has converged.
     */
    bool idle() const {
      return idle_;
    }

  private:
    std::optional<int> best_qp;  ///< Lowest QP since the last reset.
    int stable = 0;  ///< Repeats since QP last fell.
    std::size_t count = 0;  ///< Sizes recorded since QP last fell.
    std::array<std::size_t, 2 * window> sizes {};  ///< Ring of recent repeat sizes.
    bool idle_ = false;  ///< Converged.
  };

}  // namespace video
