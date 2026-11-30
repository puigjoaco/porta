/**
 * @file src/avcodec_encode.h
 * @brief Track fatal FFmpeg encoder errors so teardown never drains a failed codec.
 */
#pragma once

extern "C" {
#include <libavcodec/avcodec.h>
}

namespace video {
  /** @brief FFmpeg encoder I/O and sticky failure state, with injectable operations for tests. */
  class avcodec_encode_io_t {
  public:
    /**
     * @brief Select codec operations; production uses FFmpeg directly.
     * @param send Frame submission operation.
     * @param receive Packet retrieval operation.
     */
    explicit avcodec_encode_io_t(decltype(&avcodec_send_frame) send = avcodec_send_frame, decltype(&avcodec_receive_packet) receive = avcodec_receive_packet):
        send_ {send},
        receive_ {receive} {}

    /**
     * @brief Submit a frame, remembering unrecoverable errors.
     * @param ctx Codec context.
     * @param frame Input frame, or null to drain.
     * @return FFmpeg status.
     */
    int send(AVCodecContext *ctx, const AVFrame *frame) {
      if (failed_) {
        return AVERROR(EIO);
      }
      return record(send_(ctx, frame));
    }

    /**
     * @brief Retrieve a packet, remembering unrecoverable errors.
     * @param ctx Codec context.
     * @param packet Output packet.
     * @return FFmpeg status.
     */
    int receive(AVCodecContext *ctx, AVPacket *packet) {
      if (failed_) {
        return AVERROR(EIO);
      }
      return record(receive_(ctx, packet));
    }

    /**
     * @brief Drain only a healthy encoder; failed hardware encoders may assert if reentered.
     * @param ctx Codec context, which may be null after a move.
     */
    void drain(AVCodecContext *ctx) {
      if (!ctx || failed_ || ctx->frame_num == 0) {
        return;
      }
      if (send(ctx, nullptr) == 0) {
        auto packet = av_packet_alloc();
        if (packet) {
          while (receive(ctx, packet) == 0) {
            av_packet_unref(packet);
          }
          av_packet_free(&packet);
        }
      }
    }

  private:
    /**
     * @brief Make fatal errors sticky, excluding normal flow-control results.
     * @param status FFmpeg status.
     * @return The unchanged status.
     */
    int record(int status) {
      failed_ |= status < 0 && status != AVERROR(EAGAIN) && status != AVERROR_EOF;
      return status;
    }

    decltype(&avcodec_send_frame) send_;  ///< Frame submission operation.
    decltype(&avcodec_receive_packet) receive_;  ///< Packet retrieval operation.
    bool failed_ = false;  ///< A fatal error forbids further drain operations.
  };
}  // namespace video
