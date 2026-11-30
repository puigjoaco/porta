/**
 * @file tests/unit/test_avcodec_encode.cpp
 * @brief Regression coverage for failed encoder teardown and valid VAAPI quality selection.
 */
#include "src/avcodec_encode.h"
#include "src/platform/linux/vaapi_options.h"

#include <gtest/gtest.h>

namespace {
  int send_result;  ///< Injected frame submission result.
  int receive_result;  ///< Injected packet retrieval result.
  int sends;  ///< Number of frame submission calls.
  int receives;  ///< Number of packet retrieval calls.

  /** @brief Encoder failure/flow-control fixture with observable codec operations. */
  class AvcodecEncodeIoTest: public ::testing::Test {
  protected:
    /** @brief Reset injected operations and allocate a started encoder context. */
    void SetUp() override {
      sends = receives = 0;
      send_result = 0;
      receive_result = AVERROR_EOF;
      ctx = avcodec_alloc_context3(nullptr);
      ASSERT_NE(ctx, nullptr);
      ctx->frame_num = 1;
    }

    /** @brief Release the fake encoder context. */
    void TearDown() override {
      avcodec_free_context(&ctx);
    }

    /** @brief Count submissions and return the injected result. */
    static int send(AVCodecContext *, const AVFrame *) {
      ++sends;
      return send_result;
    }

    /** @brief Count retrievals and return the injected result. */
    static int receive(AVCodecContext *, AVPacket *) {
      ++receives;
      return receive_result;
    }

    AVCodecContext *ctx = nullptr;  ///< Fake started context, never passed to a real encoder.
    video::avcodec_encode_io_t io {send, receive};  ///< Production I/O policy with deterministic operations.
  };
}  // namespace

TEST_F(AvcodecEncodeIoTest, SendFailureNeverReentersEncoderDuringTeardown) {
  send_result = AVERROR(EIO);
  EXPECT_EQ(io.send(ctx, nullptr), AVERROR(EIO));
  send_result = 0;
  EXPECT_EQ(io.send(ctx, nullptr), AVERROR(EIO));
  EXPECT_EQ(io.receive(ctx, nullptr), AVERROR(EIO));
  io.drain(ctx);
  EXPECT_EQ(sends, 1);
  EXPECT_EQ(receives, 0);
}

TEST_F(AvcodecEncodeIoTest, ReceiveFailureNeverReentersEncoderDuringTeardown) {
  receive_result = AVERROR(EIO);
  EXPECT_EQ(io.send(ctx, nullptr), 0);
  EXPECT_EQ(io.receive(ctx, nullptr), AVERROR(EIO));
  io.drain(ctx);
  EXPECT_EQ(sends, 1);
  EXPECT_EQ(receives, 1);
}

TEST_F(AvcodecEncodeIoTest, HealthyEncoderStillDrainsAfterFlowControl) {
  receive_result = AVERROR(EAGAIN);
  EXPECT_EQ(io.receive(ctx, nullptr), AVERROR(EAGAIN));
  receive_result = AVERROR_EOF;
  io.drain(ctx);
  EXPECT_EQ(sends, 1);
  EXPECT_EQ(receives, 2);
}

TEST_F(AvcodecEncodeIoTest, NullAndUnstartedContextsAreNotDrained) {
  io.drain(nullptr);
  ctx->frame_num = 0;
  io.drain(ctx);
  EXPECT_EQ(sends, 0);
  EXPECT_EQ(receives, 0);
}

TEST_F(AvcodecEncodeIoTest, FlushSubmissionFailureDoesNotRetrievePackets) {
  send_result = AVERROR(EIO);
  io.drain(ctx);
  io.drain(ctx);
  EXPECT_EQ(sends, 1);
  EXPECT_EQ(receives, 0);
}

TEST(VaapiQualityTest, AutoUsesFastestSupportedLevelInsteadOfDriverDefaultZero) {
  EXPECT_EQ(va::quality_level(0, 7), 7);
  EXPECT_EQ(va::quality_level(1, 7), 7);
  EXPECT_EQ(va::quality_level(2, 7), 3);
  EXPECT_EQ(va::quality_level(3, 7), 1);
}

TEST(VaapiQualityTest, SmallAndUnavailableRangesNeverProduceUnsupportedLevels) {
  for (int setting = 0; setting <= 3; ++setting) {
    EXPECT_EQ(va::quality_level(setting, 1), 1);
    EXPECT_EQ(va::quality_level(setting, 0), 0);
  }
}
