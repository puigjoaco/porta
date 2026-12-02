/**
 * @file tests/integration/test_porta_audio.cpp
 * @brief Opt-in Porta device topology, layout replacement and real monitor capture checks.
 */
#include <gtest/gtest.h>

#if defined(__linux__) && defined(SUNSHINE_BUILD_PORTA) && defined(SUNSHINE_BUILD_MICROPHONE)
  #include <algorithm>
  #include <array>
  #include <cmath>
  #include <cstdio>
  #include <cstdlib>
  #include <nlohmann/json.hpp>
  #include <opus/opus.h>
  #include <pulse/simple.h>
  #include <src/audio.h>
  #include <src/config.h>
  #include <src/globals.h>
  #include <src/microphone.h>
  #include <src/utility.h>
  #include <thread>
  #include <vector>

namespace {
  /**
   * @brief Query only the private Pulse server inherited from the isolated harness.
   * @param command Fixed pactl introspection command; never constructed from user data.
   * @return Parsed server response.
   */
  nlohmann::json pulse_query(const char *command) {
    auto pipe = popen(command, "r");
    EXPECT_NE(pipe, nullptr);
    if (!pipe) {
      return {};
    }
    std::string output;
    std::array<char, 4096> buffer;
    while (fgets(buffer.data(), buffer.size(), pipe)) {
      output += buffer.data();
    }
    EXPECT_EQ(pclose(pipe), 0);
    return nlohmann::json::parse(output);
  }

  /**
   * @brief Assert one selected sink, one native microphone and the required capture monitor.
   * @param name Expected stable sink name.
   * @param channels Negotiated number of sink channels.
   */
  void check_topology(const std::string &name, int channels) {
    int sinks = 0, microphones = 0, monitors = 0;
    for (const auto &sink : pulse_query("pactl --format=json list sinks")) {
      if ((sink["name"].get<std::string>().starts_with("sink-porta-") || sink["name"].get<std::string>().starts_with("sink-sunshine-"))) {
        ++sinks;
        EXPECT_EQ(sink["name"], name);
        EXPECT_EQ(sink["description"], "Porta (remote speaker)");
        const auto channel_map = sink["channel_map"].get<std::string>();
        EXPECT_EQ(std::count(channel_map.begin(), channel_map.end(), ','), channels - 1);
      }
    }
    for (const auto &source : pulse_query("pactl --format=json list sources")) {
      if (source["name"].get<std::string>().starts_with("porta_microphone")) {
        ++microphones;
        EXPECT_EQ(source["name"], "porta_microphone");
        EXPECT_EQ(source["description"], "Porta Microphone");
      } else if ((source["name"].get<std::string>().starts_with("sink-porta-") || source["name"].get<std::string>().starts_with("sink-sunshine-"))) {
        ++monitors;
        EXPECT_EQ(source["name"], name + ".monitor");
      }
    }
    EXPECT_EQ(sinks, 1);
    EXPECT_EQ(microphones, 1);
    EXPECT_EQ(monitors, 1);
    std::cout << "Porta topology: sink=" << name << " channels=" << channels << ", microphone=porta_microphone, capture_monitors=" << monitors << std::endl;
  }
}  // namespace

/** @brief A module removed after introspection is released idempotently during layout replacement. */
TEST(PortaAudioIntegration, DisappearedSinkDoesNotBlockLayoutReplacement) {
  if (!std::getenv("SUNSHINE_TEST_MICROPHONE_INTEGRATION")) {
    GTEST_SKIP() << "Requires the private PipeWire/Pulse integration harness";
  }
  auto control = platf::audio_control();
  ASSERT_NE(control, nullptr);
  const auto info = control->sink_info();
  ASSERT_TRUE(info && info->null);
  auto restore = util::fail_guard([&]() {
    control->set_sink(info->host);
  });
  ASSERT_EQ(control->set_sink(info->null->stereo), 0);
  for (const auto &sink : pulse_query("pactl --format=json list sinks")) {
    if (sink["name"] == info->null->stereo) {
      const auto command = "pactl unload-module " + std::to_string(sink["owner_module"].get<unsigned>());
      ASSERT_EQ(std::system(command.c_str()), 0);
    }
  }
  // The controller still has the removed stereo module's index. Previously the
  // NoEntity response aborted replacement and teardown tried that index again.
  ASSERT_EQ(control->set_sink(info->null->surround51), 0);
  EXPECT_EQ(pulse_query("pactl --format=json info")["default_sink_name"], info->null->surround51);
}

/** @brief An older host retains its microphone lease; the new host creates no duplicate. */
TEST(PortaAudioIntegration, LegacyMicrophoneOwnerPreventsDuplicateCreation) {
  if (!std::getenv("SUNSHINE_TEST_MICROPHONE_INTEGRATION")) {
    GTEST_SKIP() << "Requires the private PipeWire/Pulse integration harness";
  }
  const auto previous = pulse_query("pactl --format=json info")["default_source_name"].get<std::string>();
  const auto module = pulse_query("pactl load-module module-remap-source master=porta_fixture.monitor source_name=sunshine_microphone").get<unsigned>();
  auto cleanup = util::fail_guard([&]() {
    const auto command = "pactl unload-module " + std::to_string(module);
    EXPECT_EQ(std::system(command.c_str()), 0);
  });
  int error;
  auto encoder = opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, &error);
  ASSERT_NE(encoder, nullptr);
  auto free_encoder = util::fail_guard([&]() {
    opus_encoder_destroy(encoder);
  });
  auto receiver = microphone::create();
  ASSERT_NE(receiver, nullptr);
  std::array<int16_t, 960> pcm {};
  std::array<unsigned char, 1024> encoded {};
  for (uint32_t seq = 0; seq < 30; ++seq) {
    const auto size = opus_encode(encoder, pcm.data(), pcm.size(), encoded.data(), encoded.size());
    ASSERT_GT(size, 0);
    receiver->push({true, seq, uint64_t(seq) * 960, std::string(reinterpret_cast<char *>(encoded.data()), size)});
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  int legacy_sources = 0;
  for (const auto &source : pulse_query("pactl --format=json list sources")) {
    EXPECT_NE(source["name"], "porta_microphone");
    if (source["name"] == "sunshine_microphone") {
      ++legacy_sources;
    }
  }
  EXPECT_EQ(legacy_sources, 1);
  EXPECT_EQ(pulse_query("pactl --format=json info")["default_source_name"], previous);
}

TEST(PortaAudioIntegration, OneSpeakerAndMicrophoneAcrossStereoSurroundAndRetainedContext) {
  if (!std::getenv("SUNSHINE_TEST_MICROPHONE_INTEGRATION")) {
    GTEST_SKIP() << "Requires the private PipeWire/Pulse integration harness";
  }
  const auto previous_sink = config::audio.sink;
  const auto previous_policy = config::audio.microphone_switch_default;
  auto restore = util::fail_guard([&]() {
    config::audio.sink = previous_sink;
    config::audio.microphone_switch_default = previous_policy;
  });
  config::audio.sink.clear();
  config::audio.microphone_switch_default = false;
  auto control = platf::audio_control();
  ASSERT_NE(control, nullptr);
  auto info = control->sink_info();
  ASSERT_TRUE(info && info->null);
  for (const auto &sink : pulse_query("pactl --format=json list sinks")) {
    ASSERT_FALSE((sink["name"].get<std::string>().starts_with("sink-porta-") || sink["name"].get<std::string>().starts_with("sink-sunshine-")));
  }
  auto restore_sink = util::fail_guard([&]() {
    control->set_sink(info->host);
  });
  ASSERT_EQ(control->set_sink(info->null->stereo), 0);

  int error;
  auto encoder = opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, &error);
  ASSERT_NE(encoder, nullptr);
  auto free_encoder = util::fail_guard([&]() {
    opus_encoder_destroy(encoder);
  });
  auto receiver = microphone::create();
  ASSERT_NE(receiver, nullptr);
  std::array<int16_t, 960> silence {};
  std::array<unsigned char, 1024> encoded {};
  for (int seq = 0; seq < 15; ++seq) {
    auto bytes = opus_encode(encoder, silence.data(), silence.size(), encoded.data(), encoded.size());
    ASSERT_GT(bytes, 0);
    receiver->push({true, uint32_t(seq), uint64_t(seq) * 960, std::string(reinterpret_cast<char *>(encoded.data()), bytes)});
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  for (const auto channels : {2, 6, 8, 2}) {
    auto mapping = channels == 2 ? platf::speaker::map_stereo.data() : channels == 6 ? platf::speaker::map_surround51.data() :
                                                                                       platf::speaker::map_surround71.data();
    auto name = channels == 2 ? info->null->stereo : channels == 6 ? info->null->surround51 :
                                                                     info->null->surround71;
    // Reuse the controller without another set_sink: display lifetime can span sessions.
    auto capture = control->microphone(mapping, channels, 48000, 240, false, false);
    ASSERT_NE(capture, nullptr);
    check_topology(name, channels);
    EXPECT_EQ(pulse_query("pactl --format=json info")["default_sink_name"], name);
    ASSERT_EQ(control->set_sink(name), 0);  // Repeated selection must not duplicate the node.
    if (channels == 2) {
      EXPECT_NE(control->set_sink(info->null->surround51), 0);  // Keep an active stream's layout.
    }

    // Capture a known signal through the real sink monitor, including every surround channel.
    pa_sample_spec format {PA_SAMPLE_FLOAT32, 48000, uint8_t(channels)};
    const pa_channel_position_t positions[] {PA_CHANNEL_POSITION_FRONT_LEFT, PA_CHANNEL_POSITION_FRONT_RIGHT, PA_CHANNEL_POSITION_FRONT_CENTER, PA_CHANNEL_POSITION_LFE, PA_CHANNEL_POSITION_REAR_LEFT, PA_CHANNEL_POSITION_REAR_RIGHT, PA_CHANNEL_POSITION_SIDE_LEFT, PA_CHANNEL_POSITION_SIDE_RIGHT};
    pa_channel_map channel_map {};
    channel_map.channels = channels;
    std::copy_n(positions, channels, channel_map.map);
    auto playback = pa_simple_new(nullptr, "Porta audio fixture", PA_STREAM_PLAYBACK, name.c_str(), "synthetic tone", &format, &channel_map, nullptr, &error);
    ASSERT_NE(playback, nullptr);
    std::jthread writer([&]() {
      std::vector<float> tone(480 * channels);
      for (int i = 0; i < 480; ++i) {
        for (int channel = 0; channel < channels; ++channel) {
          tone[i * channels + channel] = 0.25f * std::sin(i * 0.1f);
        }
      }
      for (int i = 0; i < 100; ++i) {
        if (pa_simple_write(playback, tone.data(), tone.size() * sizeof(float), &error) < 0) {
          ADD_FAILURE() << "Synthetic playback failed";
          break;
        }
      }
      EXPECT_EQ(pa_simple_drain(playback, &error), 0);
      pa_simple_free(playback);
    });
    std::vector<float> frame(240 * channels);
    std::vector<double> power(channels);
    for (int i = 0; i < 200; ++i) {
      ASSERT_EQ(capture->sample(frame), platf::capture_e::ok);
      for (size_t sample = 0; sample < frame.size(); ++sample) {
        power[sample % channels] += frame[sample] * frame[sample];
      }
    }
    for (auto value : power) {
      EXPECT_GT(value, 1.0);
    }
  }
  receiver.reset();
  ASSERT_EQ(control->set_sink(info->host), 0);
  EXPECT_EQ(pulse_query("pactl --format=json info")["default_sink_name"], info->host);
  restore_sink.disable();
  control.reset();
  for (const auto &sink : pulse_query("pactl --format=json list sinks")) {
    EXPECT_FALSE((sink["name"].get<std::string>().starts_with("sink-porta-") || sink["name"].get<std::string>().starts_with("sink-sunshine-")));
  }
}

TEST(PortaAudioIntegration, CapturePipelineSwitchesAndRestoresWithRetainedDisplayContext) {
  if (!std::getenv("SUNSHINE_TEST_MICROPHONE_INTEGRATION")) {
    GTEST_SKIP() << "Requires the private PipeWire/Pulse integration harness";
  }
  const auto original = pulse_query("pactl --format=json info")["default_sink_name"];
  const auto previous_audio = config::audio;
  const auto previous_mail = mail::man;
  auto restore = util::fail_guard([&]() {
    config::audio = previous_audio;
    mail::man = previous_mail;
  });
  config::audio.sink.clear();
  config::audio.stream = true;
  auto display_context = audio::get_audio_ctx_ref();
  ASSERT_TRUE(display_context);
  ASSERT_NE(display_context->control, nullptr);
  for (int channels : {2, 6, 8, 2}) {
    auto session = std::make_shared<safe::mail_raw_t>();
    mail::man = session;
    auto packets = session->queue<audio::packet_t>(mail::audio_packets);
    std::jthread stop([&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      session->event<bool>(mail::shutdown)->raise(true);
    });
    audio::capture(session, audio::config_t {.packetDuration = 5, .channels = channels}, nullptr);
    ASSERT_TRUE(packets->peek()) << "Audio pipeline produced no encoded packets";
    const auto name = channels == 2 ? "sink-porta-stereo" : channels == 6 ? "sink-porta-surround51" :
                                                                            "sink-porta-surround71";
    EXPECT_EQ(pulse_query("pactl --format=json info")["default_sink_name"], name);
    int virtual_sinks = 0;
    for (const auto &sink : pulse_query("pactl --format=json list sinks")) {
      if ((sink["name"].get<std::string>().starts_with("sink-porta-") || sink["name"].get<std::string>().starts_with("sink-sunshine-"))) {
        ++virtual_sinks;
        EXPECT_EQ(sink["name"], name);
      }
    }
    EXPECT_EQ(virtual_sinks, 1);
  }
  display_context = {};
  EXPECT_EQ(pulse_query("pactl --format=json info")["default_sink_name"], original);
}

TEST(PortaAudioIntegration, CapturePreparesLayoutWhenLegacyVirtualSinkIsAlreadyDefault) {
  if (!std::getenv("SUNSHINE_TEST_MICROPHONE_INTEGRATION")) {
    GTEST_SKIP() << "Requires the private PipeWire/Pulse integration harness";
  }
  const auto original = pulse_query("pactl --format=json info")["default_sink_name"].get<std::string>();
  // A crashed older host leaves its stereo sink loaded, duplicated and selected as default.
  pulse_query("pactl load-module module-null-sink sink_name=sink-sunshine-stereo");
  pulse_query("pactl load-module module-null-sink sink_name=sink-sunshine-stereo");
  pulse_query("pactl load-module module-null-sink sink_name=sink-sunshine-surround51");
  std::system("pactl set-default-sink sink-sunshine-stereo");
  const auto previous_audio = config::audio;
  const auto previous_mail = mail::man;
  auto restore = util::fail_guard([&]() {
    config::audio = previous_audio;
    mail::man = previous_mail;
    std::system(("pactl set-default-sink " + original).c_str());
  });
  config::audio.sink.clear();
  config::audio.stream = true;
  auto display_context = audio::get_audio_ctx_ref();
  ASSERT_TRUE(display_context);
  for (int channels : {2, 6}) {
    auto session = std::make_shared<safe::mail_raw_t>();
    mail::man = session;
    auto packets = session->queue<audio::packet_t>(mail::audio_packets);
    std::jthread stop([&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      session->event<bool>(mail::shutdown)->raise(true);
    });
    audio::capture(session, audio::config_t {.packetDuration = 5, .channels = channels}, nullptr);
    ASSERT_TRUE(packets->peek()) << "Audio pipeline produced no encoded packets";
    const std::string name = channels == 2 ? "sink-porta-stereo" : "sink-porta-surround51";
    EXPECT_EQ(pulse_query("pactl --format=json info")["default_sink_name"], name);
    int virtual_sinks = 0;
    for (const auto &sink : pulse_query("pactl --format=json list sinks")) {
      if ((sink["name"].get<std::string>().starts_with("sink-porta-") || sink["name"].get<std::string>().starts_with("sink-sunshine-"))) {
        ++virtual_sinks;
        EXPECT_EQ(sink["name"], name);
        EXPECT_EQ(sink["description"], "Porta (remote speaker)");
      }
    }
    EXPECT_EQ(virtual_sinks, 1);
  }
  display_context = {};
}

TEST(PortaAudioIntegration, AdoptsDesignatedLegacyVirtualModulesWithoutDuplicatingDevices) {
  if (!std::getenv("SUNSHINE_TEST_MICROPHONE_INTEGRATION")) {
    GTEST_SKIP() << "Requires the private PipeWire/Pulse integration harness";
  }
  const auto original = pulse_query("pactl --format=json info")["default_sink_name"];
  pulse_query("pactl load-module module-null-sink sink_name=sink-sunshine-stereo");
  pulse_query("pactl load-module module-null-sink sink_name=sink-sunshine-surround51");
  pulse_query("pactl load-module module-null-sink sink_name=sink-sunshine-surround71");
  pulse_query("pactl load-module module-null-sink sink_name=sink-sunshine-stereo");
  pulse_query("pactl load-module module-null-sink sink_name=sink-sunshine-surround51");
  auto control = platf::audio_control();
  ASSERT_NE(control, nullptr);
  auto info = control->sink_info();
  ASSERT_TRUE(info && info->null);
  auto restore_sink = util::fail_guard([&]() {
    control->set_sink(info->host);
  });
  ASSERT_EQ(control->set_sink(info->null->surround51), 0);
  int virtual_sinks = 0;
  for (const auto &sink : pulse_query("pactl --format=json list sinks")) {
    if ((sink["name"].get<std::string>().starts_with("sink-porta-") || sink["name"].get<std::string>().starts_with("sink-sunshine-"))) {
      ++virtual_sinks;
      EXPECT_EQ(sink["name"], info->null->surround51);
      EXPECT_EQ(sink["description"], "Porta (remote speaker)");
    }
  }
  EXPECT_EQ(virtual_sinks, 1);
  ASSERT_EQ(control->set_sink(info->host), 0);
  EXPECT_EQ(pulse_query("pactl --format=json info")["default_sink_name"], original);
}
#endif
