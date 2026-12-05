/**
 * @file src/video_nalu.h
 * @brief Trailing H.264/HEVC filler-data NAL unit trimming for outgoing video frames.
 */
#pragma once

// standard includes
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace stream {

  /**
   * @brief Drop filler-data NAL units at the end of an Annex B H.264 or HEVC access unit.
   *
   * Rate controllers that pad to a constant bitrate (for example Mesa VA-API CBR) append
   * filler-data NAL units (H.264 type 12, HEVC type 38) after the slices of a frame. Their
   * payload is only 0xFF bytes and the RBSP stop bit, so decoders discard them. Trimming
   * walks backward over the filler bytes only: a frame without trailing filler costs a
   * couple of byte compares and nothing is copied.
   *
   * @param video_format 0 = H.264, 1 = HEVC; other formats are returned unchanged.
   * @param payload Encoded access unit.
   * @return `payload` shortened to exclude trailing filler-data NAL units.
   */
  [[nodiscard]] inline std::string_view trim_trailing_filler_nalus(int video_format, std::string_view payload) {
    if (video_format != 0 && video_format != 1) {
      return payload;
    }

    const auto *data = reinterpret_cast<const std::uint8_t *>(payload.data());
    const std::size_t header_size = video_format == 0 ? 1 : 2;
    std::size_t end = payload.size();

    while (true) {
      // filler_data_rbsp(): 0xFF bytes, then rbsp_trailing_bits() (0x80).
      if (end == 0 || data[end - 1] != 0x80) {
        break;
      }
      std::size_t pos = end - 1;
      while (pos > 0 && data[pos - 1] == 0xFF) {
        --pos;
      }

      // The NAL header and a 3-byte start code must precede the 0xFF run.
      if (pos < header_size + 3) {
        break;
      }
      const std::size_t header = pos - header_size;
      const bool is_filler = video_format == 0 ?
                               (data[header] & 0x9F) == 12 :  // forbidden_zero_bit = 0, nal_unit_type = 12
                               (data[header] & 0xFE) == (38 << 1) && (data[header + 1] & 0x07) != 0;  // FD_NUT, nuh_temporal_id_plus1 > 0
      if (!is_filler || data[header - 1] != 0x01 || data[header - 2] != 0x00 || data[header - 3] != 0x00) {
        break;
      }

      // Emulation prevention keeps 00 00 01 out of NAL payloads, so this is a real start code.
      end = header - 3;
      if (end > 0 && data[end - 1] == 0x00) {
        --end;  // zero_byte of a 4-byte start code
      }
    }

    // A frame of nothing but filler is malformed; leave it for the decoder to reject.
    return end == 0 ? payload : payload.substr(0, end);
  }

}  // namespace stream
