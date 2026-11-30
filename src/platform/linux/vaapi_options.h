/**
 * @file src/platform/linux/vaapi_options.h
 * @brief Pure VAAPI option selection shared by setup and regression tests.
 */
#pragma once

#include <algorithm>

namespace va {
  /**
   * @brief Select a supported nonzero quality level, favoring latency in automatic mode.
   *
   * Explicit presets use 1..EncQualityRange. The driver-default value zero
   * fails HEVC on Coffee Lake iHD 26.1.2 after its first packet.
   * @param configured Sunshine quality setting: auto, low, medium, or high.
   * @param fastest Maximum quality level advertised by the selected entrypoint.
   * @return Supported quality level, or zero when no range is advertised.
   */
  inline int quality_level(int configured, int fastest) {
    if (fastest <= 0) {
      return 0;
    }
    switch (configured) {
      case 2:
        return std::max(1, fastest / 2);
      case 3:
        return 1;
      default:
        return fastest;
    }
  }
}  // namespace va
