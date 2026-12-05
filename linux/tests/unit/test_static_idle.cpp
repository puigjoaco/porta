/**
 * @file tests/unit/test_static_idle.cpp
 * @brief Static-screen idle: convergence rule and verbatim resend of the final frame.
 */
// test includes
#include "../tests_common.h"

// standard includes
#include <algorithm>
#include <array>
#include <thread>
#include <vector>

// lib includes
#include <boost/asio.hpp>

// local includes
#include "src/static_idle.h"
#include "src/video.h"

namespace stream {
  struct session_t;
  void videoBroadcastThread(boost::asio::ip::udp::socket &sock);

  namespace testing {
    std::shared_ptr<session_t> loopback_video_session(const boost::asio::ip::udp::endpoint &peer, bool static_idle);
  }  // namespace testing
}  // namespace stream

namespace {
  // hevc_nvenc, CBR 30 Mbps, 1440x3120@60, p1/ULL: a whole new desktop image
  // (frame 0) followed by repeats of it. PSNR rises 25.4 -> 57.17 dB; it is
  // 57.16 dB at frame 40 and 57.17 dB at frame 150.
  constexpr std::array<int, 60> hevc_qp {47, 37, 34, 32, 30, 28, 26, 24, 22, 20, 18, 17, 15, 14, 14, 13, 12, 11, 10, 10, 10, 10, 10, 9, 10, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
  constexpr std::array<std::size_t, 60> hevc_bytes {50787, 116621, 55994, 46569, 36009, 35578, 38143, 38693, 40755, 36013, 38373, 35889, 35619, 32648, 27434, 24075, 22385, 25256, 27811, 22256, 19380, 15407, 17399, 15460, 12002, 13884, 11552, 15573, 13337, 11914, 14683, 11306, 8762, 11027, 8208, 10546, 9281, 11025, 9738, 10524, 9245, 10334, 8827, 10279, 8727, 10270, 8661, 10247, 8606, 10239, 8599, 10232, 8597, 10240, 8600, 10234, 8597, 10237, 8603, 10235};

  int first_idle(video::static_idle_t &idle, const int *qp, const std::size_t *bytes, int count) {
    for (int i = 0; i < count; ++i) {
      idle.encoded(i != 0, qp[i], bytes[i]);
      if (idle.idle()) {
        return i;
      }
    }
    return -1;
  }
}  // namespace

TEST(StaticIdleTest, MeasuredHevcRefinementGoesIdleOnlyAfterConvergence) {
  video::static_idle_t idle;
  EXPECT_EQ(first_idle(idle, hevc_qp.data(), hevc_bytes.data(), static_cast<int>(hevc_qp.size())), 40);
}

TEST(StaticIdleTest, FlatQpAndSizeGoIdleAfterTwoWindows) {
  video::static_idle_t idle;
  idle.encoded(false, 30, 50000);
  // The first repeat sets the lowest QP; two flat windows must follow it.
  for (int i = 0; i < 2 * video::static_idle_t::window; ++i) {
    idle.encoded(true, 12, 14000);
    EXPECT_FALSE(idle.idle()) << i;
  }
  idle.encoded(true, 12, 14000);
  EXPECT_TRUE(idle.idle());
}

TEST(StaticIdleTest, PaddedCbrFramesStillGoIdleOnceQpStops) {
  // h264_nvenc pads every frame to the CBR budget, so size alone never flattens
  // downward; QP alone decides. Measured: QP 43 -> 5 by repeat 13, then constant.
  video::static_idle_t idle;
  const std::array<int, 14> qp {43, 38, 32, 27, 24, 21, 19, 17, 15, 13, 9, 8, 6, 5};
  for (std::size_t i = 0; i < qp.size(); ++i) {
    idle.encoded(i != 0, qp[i], 41667);
    EXPECT_FALSE(idle.idle());
  }
  for (int i = 0; i < 2 * video::static_idle_t::window; ++i) {
    idle.encoded(true, 5, 41667);
  }
  EXPECT_TRUE(idle.idle());
}

TEST(StaticIdleTest, ShrinkingRepeatsAtConstantQpAreStillRefining) {
  video::static_idle_t idle;
  idle.encoded(false, 20, 60000);
  std::size_t size = 40000;
  for (int i = 0; i < 40; ++i) {
    idle.encoded(true, 10, size);
    size = size * 85 / 100;  // more than 10% smaller per window: refinement continues
    if (size > 2000) {
      EXPECT_FALSE(idle.idle()) << i;
    }
  }
}

TEST(StaticIdleTest, LowerQpRestartsTheWait) {
  video::static_idle_t idle;
  idle.encoded(false, 30, 50000);
  for (int i = 0; i < 2 * video::static_idle_t::window - 1; ++i) {
    idle.encoded(true, 12, 14000);
  }
  idle.encoded(true, 11, 14000);
  for (int i = 0; i < 2 * video::static_idle_t::window - 1; ++i) {
    idle.encoded(true, 11, 14000);
    EXPECT_FALSE(idle.idle()) << i;
  }
  idle.encoded(true, 11, 14000);
  EXPECT_TRUE(idle.idle());
}

TEST(StaticIdleTest, NewContentIdrOrUnknownQpNeverStaysIdle) {
  video::static_idle_t idle;
  auto converge = [&] {
    idle.encoded(false, 30, 50000);
    for (int i = 0; i <= 2 * video::static_idle_t::window; ++i) {
      idle.encoded(true, 12, 14000);
    }
    ASSERT_TRUE(idle.idle());
  };
  converge();
  idle.encoded(false, 12, 14000);  // new image or IDR
  EXPECT_FALSE(idle.idle());
  converge();
  idle.reset();  // reference invalidation
  EXPECT_FALSE(idle.idle());
  converge();
  idle.encoded(true, std::nullopt, 14000);
  EXPECT_FALSE(idle.idle());

  // Encoders without QP statistics keep today's repeat frames.
  video::static_idle_t unknown;
  unknown.encoded(false, std::nullopt, 50000);
  for (int i = 0; i < 100; ++i) {
    unknown.encoded(true, std::nullopt, 14000);
  }
  EXPECT_FALSE(unknown.idle());
}

TEST(StaticIdleTest, FinalFrameReplaysContinueForTheWholeIdlePeriod) {
  using namespace std::chrono_literals;
  // First replay 100 ms after going idle, then 1 s, then every 2 s with no end:
  // an outage that swallowed a whole change is revealed within 2 s of the link
  // returning. Steady cost: one final frame per 2 s.
  EXPECT_EQ(video::static_idle_t::replay_gap(0), 100ms);
  EXPECT_EQ(video::static_idle_t::replay_gap(0) + video::static_idle_t::replay_gap(1), 1000ms);
  for (int replays = 2; replays < 1000; ++replays) {
    EXPECT_EQ(video::static_idle_t::replay_gap(replays), 2000ms);
  }
}

namespace {
  using udp = boost::asio::ip::udp;

  std::vector<std::vector<char>> receive_all(udp::socket &receiver, std::chrono::milliseconds quiet) {
    std::vector<std::vector<char>> datagrams;
    std::array<char, 65536> buffer;
    auto last = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - last < quiet) {
      boost::system::error_code error;
      const auto size = receiver.receive(boost::asio::buffer(buffer), 0, error);
      if (!error) {
        datagrams.emplace_back(buffer.data(), buffer.data() + size);
        last = std::chrono::steady_clock::now();
      } else {
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
    }
    return datagrams;
  }

  std::vector<std::vector<char>> send_frame_then_resend(bool static_idle) {
    boost::asio::io_context io;
    const auto loopback = boost::asio::ip::address_v4::loopback();
    udp::socket receiver(io, udp::endpoint(loopback, 0));
    receiver.non_blocking(true);
    udp::socket sender(io, udp::endpoint(loopback, 0));
    auto session = stream::testing::loopback_video_session(receiver.local_endpoint(), static_idle);

    auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
    auto broadcast_shutdown = mail::man->event<bool>(mail::broadcast_shutdown);
    broadcast_shutdown->reset();
    std::jthread network([&] {
      stream::videoBroadcastThread(sender);
    });

    std::vector<uint8_t> payload(5000);
    for (std::size_t i = 0; i < payload.size(); ++i) {
      payload[i] = static_cast<uint8_t>(i * 7);
    }
    auto frame = std::make_unique<video::packet_raw_generic>(std::move(payload), 1, false);
    frame->channel_data = session.get();
    packets->raise(std::move(frame));
    auto first = receive_all(receiver, std::chrono::milliseconds(200));

    // Two replays while idle: every one carries the whole final frame.
    std::vector<std::vector<char>> second;
    for (int replay = 0; replay < 2; ++replay) {
      auto resend = std::make_unique<video::packet_raw_generic>(std::vector<uint8_t> {}, 1, false);
      resend->channel_data = session.get();
      resend->resend_last_frame = true;
      packets->raise(std::move(resend));
      auto copy = receive_all(receiver, std::chrono::milliseconds(200));
      second.insert(second.end(), copy.begin(), copy.end());
    }

    // Stop only the sender thread; the shared packet queue stays usable.
    broadcast_shutdown->raise(true);
    auto wake = std::make_unique<video::packet_raw_generic>(std::vector<uint8_t> {}, 2, false);
    wake->channel_data = session.get();
    packets->raise(std::move(wake));
    network.join();
    broadcast_shutdown->reset();
    mail::man->event<bool>(mail::broadcast_shutdown)->reset();

    EXPECT_FALSE(first.empty());
    first.insert(first.end(), second.begin(), second.end());
    return first;
  }
}  // namespace

TEST(StaticIdleResendTest, ResendsTheLastFrameVerbatimOnlyForStaticIdleClients) {
  auto datagrams = send_frame_then_resend(true);
  ASSERT_EQ(datagrams.size() % 3, 0u);
  const auto half = datagrams.size() / 3;
  ASSERT_GE(half, 4u);  // 5000 bytes over 1392-byte packets plus parity
  // The final data shard goes out unpadded; its replays must keep that short size.
  std::size_t full_size = 0;
  for (std::size_t i = 0; i < half; ++i) {
    full_size = std::max(full_size, datagrams[i].size());
  }
  EXPECT_TRUE(std::any_of(datagrams.begin(), datagrams.begin() + half, [&](const auto &d) {
    return d.size() < full_size;
  })) << "no short FLAG_EOF shard in the original send";
  for (std::size_t i = 0; i < half; ++i) {
    EXPECT_EQ(datagrams[i], datagrams[half + i]) << "datagram " << i;
    EXPECT_EQ(datagrams[i], datagrams[2 * half + i]) << "datagram " << i;
  }

  // Old clients never negotiated it: a stray marker sends nothing.
  auto legacy = send_frame_then_resend(false);
  EXPECT_EQ(legacy.size(), half);
}
