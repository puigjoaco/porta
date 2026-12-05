/**
 * @file tests/unit/test_video_wire_opt.cpp
 * @brief Video wire-byte savings: unpadded FLAG_EOF shards, short parity for one-shard
 *        FEC blocks, and trailing filler NAL trimming.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// lib includes
#include <boost/asio.hpp>
#include <rs.h>

// local includes
#include <src/platform/common.h>
#include <src/video_nalu.h>

namespace stream {
  std::vector<uint8_t> concat_and_insert(uint64_t insert_size, uint64_t slice_size, const std::string_view &data1, const std::string_view &data2);

  namespace testing {
    struct fec_test_result_t {
      size_t data_shards;
      size_t nr_shards;
      size_t percentage;
      size_t blocksize;
      size_t prefixsize;
      size_t last_data_shard_size;
      std::vector<std::vector<uint8_t>> wire_shards;
      std::vector<std::vector<uint8_t>> full_shards;
    };

    fec_test_result_t encode_fec_block_for_test(
      const std::string_view &payload,
      size_t blocksize,
      size_t fecpercentage,
      size_t minparityshards,
      size_t prefixsize
    );
  }  // namespace testing
}  // namespace stream

namespace {

  constexpr size_t IPV4_UDP_OVERHEAD = 20 + 8;
  constexpr size_t VIDEO_PACKET_RAW_SIZE = 32;  // RTP (12) + reserved (4) + NV_VIDEO_PACKET (16)
  constexpr size_t VIDEO_SHORT_FRAME_HEADER_SIZE = 8;
  constexpr size_t ENC_VIDEO_HEADER_SIZE = 32;  // iv (12) + frameNumber (4) + tag (16)
  constexpr size_t DEFAULT_PACKETSIZE = 1392;
  constexpr size_t DEFAULT_BLOCKSIZE = DEFAULT_PACKETSIZE + 16;
  constexpr size_t PAYLOAD_BLOCKSIZE = DEFAULT_BLOCKSIZE - VIDEO_PACKET_RAW_SIZE;

  std::string_view as_view(const std::vector<uint8_t> &bytes) {
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
  }

  /// Frame payload as stream.cpp builds it: frame header plus video, one packet header per shard.
  std::vector<uint8_t> make_packetized_frame(size_t video_bytes, uint32_t seed = 0) {
    std::string header(VIDEO_SHORT_FRAME_HEADER_SIZE, '\x01');
    std::string body(video_bytes, '\0');
    for (size_t i = 0; i < video_bytes; ++i) {
      body[i] = static_cast<char>((i * 37u + 13u + seed) & 0xFFu);
    }
    return stream::concat_and_insert(VIDEO_PACKET_RAW_SIZE, PAYLOAD_BLOCKSIZE, header, body);
  }

  /// Same choice as broadcastVideo(): a block that fits in one shard is coded over its length.
  stream::testing::fec_test_result_t encode_like_host(const std::vector<uint8_t> &payload, bool short_parity, size_t prefixsize = 0) {
    const auto shard_blocksize = short_parity && payload.size() < DEFAULT_BLOCKSIZE ? payload.size() : DEFAULT_BLOCKSIZE;
    return stream::testing::encode_fec_block_for_test(as_view(payload), shard_blocksize, 20, 2, prefixsize);
  }

  /// Receive side of RtpVideoQueue.c: zero-pad every shard to the full size, then decode.
  bool recover(const stream::testing::fec_test_result_t &encoded, const std::vector<size_t> &lost, std::vector<std::vector<uint8_t>> &rx) {
    rx.assign(encoded.nr_shards, std::vector<uint8_t>(DEFAULT_BLOCKSIZE, 0));
    std::vector<uint8_t *> ptrs(encoded.nr_shards);
    std::vector<uint8_t> marks(encoded.nr_shards, 0);
    for (size_t i = 0; i < encoded.nr_shards; ++i) {
      if (std::ranges::find(lost, i) != lost.end()) {
        marks[i] = 1;
      } else {
        std::ranges::copy(encoded.wire_shards[i], rx[i].begin());
      }
      ptrs[i] = rx[i].data();
    }
    auto *rs = reed_solomon_new(static_cast<int>(encoded.data_shards), static_cast<int>(encoded.nr_shards - encoded.data_shards));
    const int rc = reed_solomon_decode(rs, ptrs.data(), marks.data(), static_cast<int>(encoded.nr_shards), static_cast<int>(DEFAULT_BLOCKSIZE));
    reed_solomon_release(rs);
    return rc == 0;
  }

  /// Wire bytes of one encoded block, including IPv4/UDP and the optional encryption prefix.
  size_t wire_bytes(const stream::testing::fec_test_result_t &encoded, bool padded) {
    size_t total = 0;
    for (const auto &shard : encoded.wire_shards) {
      total += IPV4_UDP_OVERHEAD + encoded.prefixsize + (padded ? DEFAULT_BLOCKSIZE : shard.size());
    }
    return total;
  }

  std::vector<uint8_t> bytes(std::initializer_list<int> values) {
    std::vector<uint8_t> out;
    for (auto v : values) {
      out.push_back(static_cast<uint8_t>(v));
    }
    return out;
  }

  void append(std::vector<uint8_t> &out, const std::vector<uint8_t> &more) {
    out.insert(out.end(), more.begin(), more.end());
  }

  std::vector<uint8_t> filler_nal(int video_format, size_t ff_bytes, bool four_byte_start_code) {
    auto out = four_byte_start_code ? bytes({0, 0, 0, 1}) : bytes({0, 0, 1});
    append(out, video_format == 0 ? bytes({0x0C}) : bytes({0x4C, 0x01}));
    out.insert(out.end(), ff_bytes, 0xFF);
    out.push_back(0x80);
    return out;
  }

}  // namespace

TEST(VideoWireOptUnpaddedEof, LastDataShardCarriesOnlyItsBytes) {
  const auto frame = make_packetized_frame(PAYLOAD_BLOCKSIZE * 3 + 123 - VIDEO_SHORT_FRAME_HEADER_SIZE);
  const auto res = encode_like_host(frame, false, ENC_VIDEO_HEADER_SIZE);
  ASSERT_EQ(res.data_shards, 4u);
  ASSERT_EQ(res.nr_shards, 6u);
  EXPECT_EQ(res.wire_shards[0].size(), DEFAULT_BLOCKSIZE);
  EXPECT_EQ(res.wire_shards[2].size(), DEFAULT_BLOCKSIZE);
  EXPECT_EQ(res.wire_shards[3].size(), VIDEO_PACKET_RAW_SIZE + 123u);
  EXPECT_EQ(res.wire_shards[4].size(), DEFAULT_BLOCKSIZE);
  EXPECT_EQ(res.wire_shards[5].size(), DEFAULT_BLOCKSIZE);

  // A frame that fills its last shard exactly has no short shard.
  const auto exact = encode_like_host(make_packetized_frame(PAYLOAD_BLOCKSIZE * 2 - VIDEO_SHORT_FRAME_HEADER_SIZE), false);
  EXPECT_EQ(exact.last_data_shard_size, DEFAULT_BLOCKSIZE);
  EXPECT_EQ(exact.wire_shards[1].size(), DEFAULT_BLOCKSIZE);
}

TEST(VideoWireOptUnpaddedEof, ZeroPaddingReceiverRecoversSameLosses) {
  reed_solomon_init();
  const auto frame = make_packetized_frame(PAYLOAD_BLOCKSIZE * 4 + 317 - VIDEO_SHORT_FRAME_HEADER_SIZE);
  const auto encoded = encode_like_host(frame, false);
  ASSERT_EQ(encoded.data_shards, 5u);
  ASSERT_EQ(encoded.nr_shards, 7u);

  for (const auto &lost : std::vector<std::vector<size_t>> {{1}, {4}, {2, 4}, {0, 3}}) {
    std::vector<std::vector<uint8_t>> rx;
    ASSERT_TRUE(recover(encoded, lost, rx));
    for (auto index : lost) {
      EXPECT_EQ(rx[index], encoded.full_shards[index]) << "lost shard " << index;
    }
  }
}

TEST(VideoWireOptShortParity, OneShardParityIsThePrefixOfPaddedParity) {
  reed_solomon_init();
  for (size_t video_bytes : {size_t {1}, size_t {77}, size_t {600}, PAYLOAD_BLOCKSIZE - VIDEO_SHORT_FRAME_HEADER_SIZE - 1}) {
    const auto frame = make_packetized_frame(video_bytes);
    const auto padded = encode_like_host(frame, false);
    const auto short_parity = encode_like_host(frame, true);
    ASSERT_EQ(padded.data_shards, 1u);
    ASSERT_EQ(short_parity.nr_shards, padded.nr_shards);  // same parity count: same protection
    ASSERT_EQ(short_parity.percentage, padded.percentage);

    for (size_t i = 0; i < padded.nr_shards; ++i) {
      const auto &full = padded.full_shards[i];
      const auto &cut = short_parity.wire_shards[i];
      ASSERT_EQ(cut.size(), frame.size());
      EXPECT_TRUE(std::equal(cut.begin(), cut.end(), full.begin())) << "shard " << i;
      EXPECT_TRUE(std::all_of(full.begin() + cut.size(), full.end(), [](uint8_t b) {
        return b == 0;
      })) << "padded shard " << i << " has non-zero bytes past the data";
    }

    for (const auto &lost : std::vector<std::vector<size_t>> {{0}, {1}, {0, 1}, {0, 2}}) {
      std::vector<std::vector<uint8_t>> rx;
      ASSERT_TRUE(recover(short_parity, lost, rx));
      EXPECT_EQ(rx[0], padded.full_shards[0]) << video_bytes << " bytes, lost " << lost.size();
    }
  }
}

TEST(VideoWireOptShortParity, MultiShardBlocksKeepFullParity) {
  const auto frame = make_packetized_frame(PAYLOAD_BLOCKSIZE + 10);
  const auto res = encode_like_host(frame, true);
  ASSERT_EQ(res.data_shards, 2u);
  EXPECT_EQ(res.wire_shards[1].size(), VIDEO_PACKET_RAW_SIZE + 18u);
  for (size_t i = res.data_shards; i < res.nr_shards; ++i) {
    EXPECT_EQ(res.wire_shards[i].size(), DEFAULT_BLOCKSIZE);
  }
}

TEST(VideoWireOptUnpaddedEof, SendBatchSendsShortLastDatagram) {
  namespace asio = boost::asio;
  using asio::ip::udp;

  asio::io_context io;
  udp::socket rx_sock(io, udp::endpoint(asio::ip::address_v4::loopback(), 0));
  udp::socket tx_sock(io, udp::endpoint(asio::ip::address_v4::loopback(), 0));
  auto loopback = asio::ip::address(asio::ip::address_v4::loopback());
  const auto port = rx_sock.local_endpoint().port();

  for (const bool with_headers : {false, true}) {
    constexpr size_t blocks = 4;
    constexpr size_t tail = 213;
    const size_t header_size = with_headers ? ENC_VIDEO_HEADER_SIZE : 0;
    std::vector<char> headers(blocks * ENC_VIDEO_HEADER_SIZE);
    for (size_t i = 0; i < headers.size(); ++i) {
      headers[i] = static_cast<char>(0xA0u + (i & 0x1Fu));
    }
    // Full shards point into the frame; the short one lives in the shard buffer, as in fec::encode().
    std::vector<char> full((blocks - 1) * DEFAULT_BLOCKSIZE);
    std::vector<char> last(DEFAULT_BLOCKSIZE, 0);
    for (size_t i = 0; i < full.size(); ++i) {
      full[i] = static_cast<char>((i * 7u + 1u) & 0xFFu);
    }
    for (size_t i = 0; i < tail; ++i) {
      last[i] = static_cast<char>((i * 13u + 9u) & 0xFFu);
    }
    std::vector<platf::buffer_descriptor_t> descs {{full.data(), full.size()}, {last.data(), last.size()}};

    platf::batched_send_info_t info {
      with_headers ? headers.data() : nullptr,
      header_size,
      descs,
      DEFAULT_BLOCKSIZE,
      0,
      blocks,
      static_cast<uintptr_t>(tx_sock.native_handle()),
      loopback,
      port,
      loopback,
      tail,
    };
    ASSERT_TRUE(platf::send_batch(info));

    std::vector<char> buf(4096);
    udp::endpoint sender;
    for (size_t pkt = 0; pkt < blocks; ++pkt) {
      const size_t payload = pkt + 1 == blocks ? tail : DEFAULT_BLOCKSIZE;
      ASSERT_EQ(rx_sock.receive_from(asio::buffer(buf), sender), header_size + payload) << "packet " << pkt;
      if (with_headers) {
        EXPECT_EQ(std::memcmp(buf.data(), &headers[pkt * header_size], header_size), 0);
      }
      const char *expected = pkt + 1 == blocks ? last.data() : &full[pkt * DEFAULT_BLOCKSIZE];
      EXPECT_EQ(std::memcmp(buf.data() + header_size, expected, payload), 0) << "packet " << pkt;
    }
  }
}

TEST(VideoWireOptFillerTrim, TrimsTrailingFillerOnly) {
  for (const int format : {0, 1}) {
    const auto slice = format == 0 ? bytes({0, 0, 0, 1, 0x65, 0x88, 0x84, 0x21, 0xA0}) : bytes({0, 0, 0, 1, 0x26, 0x01, 0xAF, 0x09, 0x80});
    auto frame = slice;
    append(frame, filler_nal(format, 0, false));
    append(frame, filler_nal(format, 500, true));
    EXPECT_EQ(stream::trim_trailing_filler_nalus(format, as_view(frame)), as_view(slice)) << "format " << format;

    // Filler before a slice stays: only the tail is inspected.
    auto middle = filler_nal(format, 20, true);
    append(middle, slice);
    EXPECT_EQ(stream::trim_trailing_filler_nalus(format, as_view(middle)).size(), middle.size());

    // A frame of only filler is left alone.
    const auto only = filler_nal(format, 10, true);
    EXPECT_EQ(stream::trim_trailing_filler_nalus(format, as_view(only)).size(), only.size());
  }
}

TEST(VideoWireOptFillerTrim, KeepsNonFillerEndings) {
  // A slice ending in FF 80, an H.264 SEI (type 6), an HEVC slice whose header byte is 0x0C,
  // and a filler-looking tail with no start code before it.
  const auto h264_slice = bytes({0, 0, 0, 1, 0x41, 0x9A, 0xFF, 0xFF, 0x80});
  const auto h264_sei = bytes({0, 0, 0, 1, 0x06, 0xFF, 0x80});
  const auto hevc_slice = bytes({0, 0, 1, 0x0C, 0x01, 0xFF, 0x80});
  const auto no_start_code = bytes({0x12, 0x00, 0x01, 0x0C, 0xFF, 0x80});
  EXPECT_EQ(stream::trim_trailing_filler_nalus(0, as_view(h264_slice)).size(), h264_slice.size());
  EXPECT_EQ(stream::trim_trailing_filler_nalus(0, as_view(h264_sei)).size(), h264_sei.size());
  EXPECT_EQ(stream::trim_trailing_filler_nalus(1, as_view(hevc_slice)).size(), hevc_slice.size());
  EXPECT_EQ(stream::trim_trailing_filler_nalus(0, as_view(no_start_code)).size(), no_start_code.size());

  // AV1 is never touched, even if its bytes happen to look like H.264 filler.
  auto av1 = bytes({0x12, 0x00});
  append(av1, filler_nal(0, 8, true));
  EXPECT_EQ(stream::trim_trailing_filler_nalus(2, as_view(av1)).size(), av1.size());
}

TEST(VideoWireOptBenchmark, WireBytesPerSecond) {
  reed_solomon_init();

  struct scenario_t {
    const char *name;
    int fps;
    std::vector<size_t> frame_sizes;
  };

  // 2880x1800@120 AV1 at ~60 Mbps: 62.5 KB average, deterministic spread of 50-150%.
  scenario_t active {"AV1 2880x1800@120 ~60 Mbps", 120, {}};
  for (int i = 0; i < 120; ++i) {
    active.frame_sizes.push_back(31250 + (i * 7919) % 62501);
  }
  // Static desktop: the host repeats frames at half the stream rate, and a repeated
  // AV1 frame is a few dozen to a few hundred bytes.
  std::vector<scenario_t> scenarios {active};
  for (size_t idle_bytes : {40u, 150u, 400u}) {
    scenarios.push_back({"static desktop, 60 fps repeats", 60, std::vector<size_t>(60, idle_bytes)});
  }

  for (const bool encrypted : {false, true}) {
    const size_t prefix = encrypted ? ENC_VIDEO_HEADER_SIZE : 0;
    for (const auto &s : scenarios) {
      size_t before = 0;
      size_t old_client = 0;
      size_t new_client = 0;
      for (size_t i = 0; i < s.frame_sizes.size(); ++i) {
        const auto frame = make_packetized_frame(s.frame_sizes[i], static_cast<uint32_t>(i));
        const auto padded = encode_like_host(frame, false, prefix);
        before += wire_bytes(padded, true);
        old_client += wire_bytes(padded, false);
        new_client += wire_bytes(encode_like_host(frame, true, prefix), false);
      }
      const double scale = static_cast<double>(s.fps) / s.frame_sizes.size();
      const auto rate = [&](size_t total) {
        return total * scale;
      };
      std::ostringstream line;
      line << s.name << " frame=" << s.frame_sizes.front() << "B: before=" << static_cast<uint64_t>(rate(before)) << " B/s"
           << ", old client=" << static_cast<uint64_t>(rate(old_client)) << " B/s (-" << 100.0 * (before - old_client) / before << "%)"
           << ", new client=" << static_cast<uint64_t>(rate(new_client)) << " B/s (-" << 100.0 * (before - new_client) / before << "%)";
      // The test harness captures stdout; read these from --gtest_output=json.
      RecordProperty(std::string(encrypted ? "encrypted " : "plain ") + std::to_string(&s - scenarios.data()), line.str());
      EXPECT_LT(old_client, before);
      EXPECT_LE(new_client, old_client);
    }
  }
}

TEST(VideoWireOptBenchmark, FillerTrimCostPerFrame) {
  // Worst case for the trim: a 62.5 KB frame that ends in FF 80 but carries no filler.
  std::vector<uint8_t> frame(62500, 0x5A);
  frame[0] = 0;
  frame[1] = 0;
  frame[2] = 1;
  frame[3] = 0x26;
  frame[frame.size() - 3] = 0xFF;
  frame[frame.size() - 2] = 0xFF;
  frame.back() = 0x80;

  constexpr int iterations = 200000;
  size_t sink = 0;
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < iterations; ++i) {
    frame[4] = static_cast<uint8_t>(i);  // keep the loop from being folded
    sink += stream::trim_trailing_filler_nalus(1, as_view(frame)).size();
  }
  const auto ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / iterations;
  RecordProperty("filler_trim_ns_per_frame", std::to_string(ns));
  EXPECT_EQ(sink, frame.size() * iterations);
  EXPECT_LT(ns, 1000.0);
}
