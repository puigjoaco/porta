/**
 * @file src/host_latency.h
 * @brief Opt-in per-frame host latency trace using the monotonic clock.
 */
#pragma once

#include "logging.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string_view>

namespace host_latency {
  /** @brief Whether this process requested per-frame diagnostic logging. */
  inline bool enabled() {
    static const bool trace = [] {
      const auto value = std::getenv("SUNSHINE_HOST_LATENCY_TRACE");
      return value && std::string_view(value) == "1";
    }();
    return trace;
  }

  /**
   * @brief Record a pipeline milestone; origin joins stages without logging video content.
   * @param stage Pipeline milestone name.
   * @param origin Timestamp of PipeWire dequeue, absent for idle repeats.
   * @param frame Encoder frame index, or zero before encoding.
   */
  inline void mark(std::string_view stage, std::optional<std::chrono::steady_clock::time_point> origin, int64_t frame = 0) {
    if (enabled() && origin) {
      const auto now = std::chrono::steady_clock::now();
      BOOST_LOG(info) << "HOST_LATENCY stage=" << stage << " origin_ns="
                      << std::chrono::duration_cast<std::chrono::nanoseconds>(origin->time_since_epoch()).count()
                      << " now_ns=" << std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count()
                      << " frame=" << frame;
    }
  }
}  // namespace host_latency
