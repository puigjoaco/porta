/**
 * @file tests/unit/test_microphone.cpp
 * @brief Packet validation, replay handling and deterministic jitter/PLC scheduling.
 */
#include <gtest/gtest.h>
#include <src/config.h>
#include <src/microphone.h>
#include <vector>
using namespace std::chrono_literals;

namespace {
  /** @brief Construct a deterministic audio frame. */
  microphone::frame_t frame(uint32_t seq, const char *audio = "opus") {
    return {true, seq, uint64_t(seq) * 960, audio};
  }
}  // namespace

TEST(Microphone, RemoteSourceSwitchingIsEnabledByDefaultInAllBuilds) {
  EXPECT_TRUE(config::audio.microphone_switch_default);
}

TEST(Microphone, FramingRejectsTruncatedOversizedUnknownAndInconsistentPackets) {
  EXPECT_FALSE(microphone::parse(""));
  std::string packet(16, '\0');
  packet[0] = 1;
  packet[2] = char(0xc0);
  packet[3] = 3;
  auto stop = microphone::parse(packet);
  ASSERT_TRUE(stop);
  EXPECT_FALSE(stop->active);
  packet[1] = 1;
  EXPECT_FALSE(microphone::parse(packet));
  packet += "abc";
  packet[4] = char(0xff);
  packet[7] = char(0x80);
  packet[8] = 1;
  packet[15] = 1;
  auto audio = microphone::parse(packet);
  ASSERT_TRUE(audio);
  EXPECT_TRUE(audio->active);
  EXPECT_EQ(audio->sequence, 0x800000ffu);
  EXPECT_EQ(audio->timestamp, 0x0100000000000001ull);
  EXPECT_EQ(audio->opus, "abc");
  packet[0] = 2;
  EXPECT_FALSE(microphone::parse(packet));
  packet[0] = 1;
  packet[1] = 2;
  EXPECT_FALSE(microphone::parse(packet));
  packet[1] = 1;
  packet[2] = 0;
  EXPECT_FALSE(microphone::parse(packet));
  packet[2] = char(0xc0);
  packet.resize(1041);
  EXPECT_FALSE(microphone::parse(packet));
}

TEST(Microphone, ReordersPrimesAndRejectsReplays) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  EXPECT_TRUE(q.push(frame(0, "zero"), t));
  EXPECT_TRUE(q.push(frame(2, "two"), t + 20ms));
  EXPECT_TRUE(q.push(frame(1, "one"), t + 30ms));
  EXPECT_FALSE(q.push(frame(1), t + 31ms));
  EXPECT_FALSE(q.pop(t + 39ms));
  ASSERT_TRUE(q.pop(t + 40ms));  // zero
  EXPECT_EQ(q.pop(t + 60ms), "one");
  EXPECT_EQ(q.pop(t + 80ms), "two");
  EXPECT_FALSE(q.push(frame(0), t + 81ms));
}

TEST(Microphone, GrowsToEightyMsThenUsesLossConcealment) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  q.push(frame(0), t);
  EXPECT_EQ(q.pop(t + 40ms), "opus");
  EXPECT_FALSE(q.pop(t + 60ms));
  EXPECT_EQ(q.target_ms(), 60);
  EXPECT_FALSE(q.pop(t + 80ms));
  EXPECT_EQ(q.target_ms(), 80);
  auto plc = q.pop(t + 100ms);
  ASSERT_TRUE(plc);
  EXPECT_TRUE(plc->empty());
  EXPECT_FALSE(q.live(t + 501ms));
}

TEST(Microphone, StopCannotBeReorderedBehindAudioAndResumeCannotReplay) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  q.push(frame(10), t);
  EXPECT_TRUE(q.push({false, 11, 0, {}}, t + 10ms));
  EXPECT_FALSE(q.live(t + 10ms));
  EXPECT_FALSE(q.push(frame(10), t + 20ms));
  EXPECT_TRUE(q.push(frame(12), t + 30ms));
  EXPECT_TRUE(q.live(t + 30ms));
  EXPECT_FALSE(q.push({false, 11, 0, {}}, t + 40ms));
  EXPECT_TRUE(q.live(t + 40ms));
}

TEST(Microphone, StopBeforeFirstAudioRetainsReplayBoundaryAcrossWrap) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  EXPECT_TRUE(q.push({false, 0xffffffffu, 0, {}}, t));
  EXPECT_FALSE(q.push(frame(0xfffffffeu), t + 10ms));
  EXPECT_FALSE(q.push(frame(0xffffffffu), t + 20ms));
  EXPECT_FALSE(q.live(t + 20ms));
  EXPECT_TRUE(q.push({true, 0, 0, "resumed"}, t + 30ms));
  EXPECT_TRUE(q.live(t + 30ms));
  EXPECT_EQ(q.pop(t + 30ms + std::chrono::milliseconds(q.target_ms())), "resumed");
  EXPECT_FALSE(q.push({false, 0xfffffffeu, 0, {}}, t + 120ms));
  EXPECT_TRUE(q.live(t + 120ms));
}

TEST(Microphone, SequenceWrapAndBoundedBurstRecovery) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  EXPECT_TRUE(q.push({true, 0xffffffffu, 0, "last"}, t));
  EXPECT_TRUE(q.push({true, 0, 960, "first"}, t + 20ms));
  EXPECT_EQ(q.pop(t + 40ms), "last");
  EXPECT_EQ(q.pop(t + 60ms), "first");
  for (uint32_t i = 1; i < 1000; ++i) {
    q.push(frame(i), t + 80ms);
  }
  auto recovered = q.pop(t + 200ms);
  ASSERT_TRUE(recovered);
  EXPECT_EQ(*recovered, "opus");
}

TEST(Microphone, PcmClearsSpeechAndZeroFillsGraphUnderruns) {
  microphone::pcm_queue_t q;
  std::array<int16_t, microphone::frame_samples> frame;
  frame.fill(123);
  q.write(frame.data());
  std::array<int16_t, 1200> output;
  q.read(output.data(), output.size());
  for (size_t i = 0; i < output.size(); ++i) {
    EXPECT_EQ(output[i], i < frame.size() ? 123 : 0);
  }
  q.write(frame.data());
  q.clear();
  q.read(output.data(), output.size());
  for (auto sample : output) {
    EXPECT_EQ(sample, 0);
  }
}

TEST(Microphone, PcmOverrunLeavesHeadroomForVariableGraphQuanta) {
  microphone::pcm_queue_t q;
  std::array<int16_t, microphone::frame_samples> input;
  int16_t sample = 1;
  auto write = [&] {
    for (auto &value : input) {
      value = sample++;
    }
    q.write(input.data());
  };
  // A recorder attaches after the source has accumulated the full 40 ms bound.
  write();
  write();
  std::array<int16_t, 256> output;
  int previous = 0;
  int discontinuities = 0;
  for (int time = 0; time < 24000; ++time) {
    if (time % 960 == 1) {
      write();
    }
    if (time % 256 == 0) {
      q.read(output.data(), output.size());
      for (auto value : output) {
        ASSERT_GT(value, 0);
        if (previous && value != previous + 1) {
          ++discontinuities;
          EXPECT_EQ(value - previous, microphone::frame_samples + 1);
        }
        previous = value;
      }
    }
  }
  // Evict one stale frame once; partial trims would keep clipping later quanta.
  EXPECT_EQ(discontinuities, 1);
}

/** @brief Construct a v2 frame with a continuous sender sample clock. */
static microphone::frame_t short_frame(uint32_t sequence) {
  return {true, sequence, uint64_t(sequence) * 240, "v2", 240};
}

TEST(Microphone, V2ValidatesDurationAndStopEnvelope) {
  std::string packet(16, '\0');
  packet[0] = 2;
  packet[2] = char(240);
  auto stop = microphone::parse(packet);
  ASSERT_TRUE(stop);
  EXPECT_EQ(stop->samples, 240);
  packet[1] = 1;
  packet += "opus";
  ASSERT_TRUE(microphone::parse(packet));
  packet[3] = 1;
  EXPECT_FALSE(microphone::parse(packet));
  packet[0] = 3;
  EXPECT_FALSE(microphone::parse(packet));
}

TEST(Microphone, V2ReordersWithoutDuplicateInflationAndSchedulesFiveMs) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  ASSERT_TRUE(q.push(short_frame(0), t));
  ASSERT_TRUE(q.push(short_frame(2), t + 6ms));
  ASSERT_TRUE(q.push(short_frame(1), t + 8ms));
  EXPECT_FALSE(q.push(short_frame(1), t + 9ms));
  EXPECT_EQ(q.target_ms(), 10);
  EXPECT_FALSE(q.pop(t + 9ms));
  EXPECT_EQ(q.pop(t + 10ms), "v2");
  EXPECT_FALSE(q.pop(t + 11ms));
  EXPECT_EQ(q.pop(t + 15ms), "v2");
  EXPECT_EQ(q.pop(t + 20ms), "v2");
  EXPECT_FALSE(q.push(short_frame(0), t + 21ms));
  EXPECT_EQ(q.target_ms(), 10);
  EXPECT_FALSE(q.push({false, 1, 0, {}, 240}, t + 21ms));
  EXPECT_TRUE(q.push({false, 3, 0, {}, 240}, t + 22ms));
  EXPECT_FALSE(q.pop(t + 25ms));
  EXPECT_FALSE(q.push(short_frame(2), t + 26ms));
  EXPECT_TRUE(q.push(short_frame(4), t + 27ms));
  EXPECT_EQ(q.pop(t + 37ms), "v2");
}

TEST(Microphone, V2JitterGrowsOnMissedDeadlineAndShrinksAfterStability) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  int output = 0;
  for (int ms = 0; ms < 6000; ++ms) {
    if (ms % 5 == 0 && ms != 5) {
      q.push(short_frame(ms / 5), t + std::chrono::milliseconds(ms));
    }
    if (ms == 18) {
      q.push(short_frame(1), t + 18ms);
    }
    auto packet = q.pop(t + std::chrono::milliseconds(ms));
    if (packet) {
      EXPECT_EQ(*packet, "v2");
      ++output;
    }
    if (ms == 15) {
      EXPECT_EQ(q.target_ms(), 15);
    }
    if (ms == 5500) {
      EXPECT_EQ(q.target_ms(), 10);
    }
  }
  EXPECT_GT(output, 1190);
}

TEST(Microphone, V2LossConcealmentIsBoundedAndProtocolChangesNeedStop) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  q.push(short_frame(0), t);
  EXPECT_FALSE(q.push(frame(1), t + 1ms));
  EXPECT_EQ(q.frame_size(), 240);
  EXPECT_EQ(q.pop(t + 10ms), "v2");
  for (int i = 1; i <= 14; ++i) {
    EXPECT_FALSE(q.pop(t + 10ms + (2 * i - 1) * 5ms));
    EXPECT_EQ(q.pop(t + 10ms + 2 * i * 5ms), "");
  }
  EXPECT_EQ(q.target_ms(), 80);
  EXPECT_EQ(q.pop(t + 155ms), "");
  q.push({false, 1, 0, {}, 240}, t + 156ms);
  EXPECT_TRUE(q.push(frame(2), t + 160ms));
  EXPECT_EQ(q.frame_size(), 960);
  EXPECT_EQ(q.target_ms(), 40);
}

TEST(Microphone, V2ClockDriftAndReorderingKeepLatencyBounded) {
  for (int drift_ppm : {-1000, 1000}) {
    microphone::jitter_t q;
    auto t = microphone::clock::time_point {};
    std::vector<std::pair<int64_t, uint32_t>> arrivals;
    for (uint32_t seq = 0; seq < 12020; ++seq) {
      arrivals.emplace_back(int64_t(seq) * 5000 * (1000000 + drift_ppm) / 1000000 + (seq % 7 == 0 ? 7000 : 0), seq);
    }
    std::sort(arrivals.begin(), arrivals.end());
    size_t arrival = 0;
    int output = 0, plc = 0;
    for (int ms = 0; ms < 60000; ++ms) {
      while (arrival < arrivals.size() && arrivals[arrival].first <= int64_t(ms) * 1000) {
        q.push(short_frame(arrivals[arrival++].second), t + std::chrono::milliseconds(ms));
      }
      auto packet = q.pop(t + std::chrono::milliseconds(ms));
      if (packet) {
        ++output;
        if (packet->empty()) {
          ++plc;
        }
      }
      EXPECT_LE(q.target_ms(), 80);
    }
    EXPECT_GT(output, 11800);
    EXPECT_LT(plc, 30);
    EXPECT_TRUE(q.live(t + 59999ms));
  }
}

TEST(Microphone, V2PcmCapacityIsFifteenMsAndMuteClearsImmediately) {
  microphone::pcm_queue_t q;
  std::array<int16_t, 240> input;
  for (int value = 1; value <= 4; ++value) {
    input.fill(value);
    q.write(input.data(), input.size());
  }
  std::array<int16_t, 720> output;
  q.read(output.data(), output.size());
  for (int i = 0; i < 720; ++i) {
    EXPECT_EQ(output[i], i < 240 ? 2 : i < 480 ? 3 :
                                                 4);
  }
  q.write(input.data(), input.size());
  q.clear();
  q.read(output.data(), output.size());
  for (auto sample : output) {
    EXPECT_EQ(sample, 0);
  }
}

TEST(Microphone, V2LossBurstsStallsAndRecoveryStayBounded) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  int output = 0, concealed = 0;
  for (int ms = 0; ms < 10000; ++ms) {
    if (ms % 5 == 0 && !(ms >= 1000 && ms < 1100) && ms % 500 != 250) {
      q.push(short_frame(ms / 5), t + std::chrono::milliseconds(ms));
    }
    auto packet = q.pop(t + std::chrono::milliseconds(ms));
    if (packet) {
      ++output;
      if (packet->empty()) {
        ++concealed;
      }
    }
    EXPECT_LE(q.target_ms(), 80);
  }
  EXPECT_GT(output, 1900);
  EXPECT_GT(concealed, 0);
  EXPECT_LT(concealed, 50);
  EXPECT_TRUE(q.live(t + 9999ms));
  EXPECT_TRUE(q.pop(t + 11000ms));
  EXPECT_FALSE(q.pop(t + 11000ms));
  EXPECT_FALSE(q.push(short_frame(0), t + 11001ms));
}

TEST(Microphone, V2SingleLostPacketGrowsOnceThenConcealsAndContinues) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  q.push(short_frame(0), t);
  q.push(short_frame(2), t + 10ms);
  EXPECT_EQ(q.pop(t + 10ms), "v2");
  EXPECT_FALSE(q.pop(t + 15ms));
  EXPECT_EQ(q.target_ms(), 15);
  EXPECT_EQ(q.pop(t + 20ms), "");
  EXPECT_EQ(q.pop(t + 25ms), "v2");
  EXPECT_EQ(q.target_ms(), 15);
}

TEST(Microphone, V2PcmAbsorbsAdjacentDecodesAcrossFractionalGraphQuanta) {
  microphone::pcm_queue_t q;
  std::array<int16_t, 240> input;
  std::array<int16_t, 128> output;
  int16_t sample = 1;
  int previous = 0;
  for (int packet = 0; packet < 3; ++packet) {
    for (auto &v : input) {
      v = sample++;
    }
    q.write(input.data(), input.size());
    if (packet == 0) {
      q.read(output.data(), output.size());
      for (auto v : output) {
        EXPECT_EQ(v, ++previous);
      }
    }
  }
  for (int i = 0; i < 4; ++i) {
    q.read(output.data(), output.size());
    for (auto v : output) {
      EXPECT_EQ(v, ++previous);
    }
  }
}

TEST(Microphone, V2PcmAccommodatesLargerHardwareQuantumWithinFortyMs) {
  microphone::pcm_queue_t q;
  q.set_quantum(1024);
  std::array<int16_t, 240> input;
  for (int value = 1; value <= 7; ++value) {
    input.fill(value);
    q.write(input.data(), input.size());
  }
  std::array<int16_t, 1680> output;
  q.read(output.data(), output.size());
  for (size_t i = 0; i < output.size(); ++i) {
    EXPECT_EQ(output[i], i < 1440 ? int(i / 240) + 2 : 0);
  }
}

TEST(Microphone, StopRestartRetainsAResetMarkerUntilWorkerObservesIt) {
  microphone::jitter_t q;
  auto t = microphone::clock::time_point {};
  q.push(short_frame(0), t);
  auto before = q.generation();
  q.push({false, 1, 0, {}, 240}, t + 1ms);
  q.push(short_frame(2), t + 1ms);
  EXPECT_NE(q.generation(), before);
  auto current = q.generation();
  EXPECT_FALSE(q.push({false, 1, 0, {}, 240}, t + 2ms));
  EXPECT_EQ(q.generation(), current);
  EXPECT_EQ(q.pop(t + 11ms), "v2");
}
