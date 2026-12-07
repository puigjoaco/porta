/**
 * @file tests/unit/platform/linux/test_kwin_virtual.cpp
 * @brief Validate native virtual modes and keep encoder probes side-effect free.
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <fstream>
#include <future>
#include <limits>
#include <thread>
#include <utility>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
}

// local includes
#include "src/client_display.h"
#include "src/platform/linux/kwin_virtual.h"

TEST(KwinVirtualOutputTest, EncoderProbeNeverCreatesAnOutput) {
  EXPECT_FALSE(kwin::virtual_mode(true, false, 1920, 1080, 60, 100));
  EXPECT_FALSE(kwin::virtual_mode(false, true, 3120, 1440, 60, 100));
}

TEST(KwinVirtualOutputTest, AcceptsThePortaResizeLowerBound) {
  EXPECT_TRUE(kwin::virtual_mode(true, true, 256, 256, 60, 100));
  EXPECT_FALSE(kwin::virtual_mode(true, true, 255, 256, 60, 100));
}

TEST(KwinVirtualOutputTest, KeepsPhonePixelsIndependentOfLogicalScale) {
  const auto mode = kwin::virtual_mode(true, true, 3120, 1440, 60, 150);
  ASSERT_TRUE(mode);
  EXPECT_EQ(mode->width, 3120);
  EXPECT_EQ(mode->height, 1440);
  EXPECT_EQ(mode->refresh_mhz, 60000);
  EXPECT_DOUBLE_EQ(mode->scale, 1.5);
}

TEST(KwinVirtualOutputTest, AcceptsPortraitWithoutSwappingOrCroppingPixels) {
  const auto mode = kwin::virtual_mode(true, true, 1440, 3120, 60, 100);
  ASSERT_TRUE(mode);
  EXPECT_EQ(mode->width, 1440);
  EXPECT_EQ(mode->height, 3120);
  EXPECT_EQ(mode->refresh_mhz, 60000);
  EXPECT_DOUBLE_EQ(mode->scale, 1);
}

TEST(KwinVirtualOutputTest, KeepsClient120HzAndFractionalRefresh) {
  ASSERT_TRUE(kwin::virtual_mode(true, true, 2880, 1800, 120, 100));
  EXPECT_EQ(kwin::virtual_mode(true, true, 2880, 1800, 120, 100)->refresh_mhz, 120000);
  ASSERT_TRUE(kwin::virtual_mode(true, true, 2880, 1800, 60000.0 / 1001, 100));
  EXPECT_EQ(kwin::virtual_mode(true, true, 2880, 1800, 60000.0 / 1001, 100)->refresh_mhz, 59940);
}

#if defined(SUNSHINE_BUILD_KWIN)
  #include "src/config.h"
  #include "src/input.h"
  #include "src/platform/linux/kwin_exclusive.h"
  #include "src/platform/linux/wayland.h"
  #include "src/video.h"

  #include <boost/asio.hpp>
  #include <glad/egl.h>
  #include <lizardbyte/common/env.h>
  #include <nlohmann/json.hpp>
  #include <signal.h>
  #include <sys/socket.h>
  #include <wayland-client.h>

namespace platf {
  std::shared_ptr<display_t> kwin_display(mem_type_e type, const std::string &name, const video::config_t &config);
  std::vector<std::string> kwin_display_names();
}  // namespace platf

namespace stream {
  struct session_t;
  /** @brief Production sender entry point used only by the isolated integration benchmark. */
  void videoBroadcastThread(boost::asio::ip::udp::socket &sock);

  namespace testing {
    /** @brief Allocate a private video-only loopback session without input devices. */
    std::shared_ptr<session_t> loopback_video_session(const boost::asio::ip::udp::endpoint &peer, bool static_idle = false);
  }  // namespace testing
}  // namespace stream

TEST(KwinRecoveryTest, SilentWaylandServerHasBoundedRoundtrip) {
  int sockets[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets), 0);
  auto display = wl_display_connect_to_fd(sockets[0]);
  ASSERT_NE(display, nullptr);
  const auto cleanup = util::fail_guard([&] {
    wl_display_disconnect(display);
    close(sockets[1]);
  });
  const auto started = std::chrono::steady_clock::now();
  EXPECT_FALSE(wl::display_t::roundtrip(display));
  const auto elapsed = std::chrono::steady_clock::now() - started;
  EXPECT_GE(elapsed, std::chrono::milliseconds(900));
  EXPECT_LT(elapsed, std::chrono::seconds(2));
}

namespace platf::testing {
  extern std::function<std::shared_ptr<display_t>()> fallback_display;
  extern std::atomic_bool reject_virtual;
}  // namespace platf::testing

namespace video::testing {
  extern bool force_sync_capture;
  extern std::atomic<int> fail_first_encode_width;
}  // namespace video::testing

namespace platf {
  void kwin_watch_compositor(const std::shared_ptr<display_recovery_t> &recovery, bool exclusive, bool unavailable);
}

namespace {
  /** @brief Physical ultrawide substitute; never opens a host capture/input device. */
  class recovery_fallback_t: public platf::display_t {
  public:
    /** @brief Use the defective physical aspect ratio to expose capture reinitialization. */
    recovery_fallback_t() {
      width = env_width = 1280;
      height = env_height = 540;
    }

    /** @brief Generate identifiable physical frames until common capture requests reinit. */
    platf::capture_e capture(const push_captured_image_cb_t &push, const pull_free_image_cb_t &pull, bool *) override {
      while (true) {
        std::shared_ptr<platf::img_t> image;
        if (!pull(image)) {
          return platf::capture_e::ok;
        }
        image->frame_timestamp = std::chrono::steady_clock::now();
        if (!push(std::move(image), true)) {
          return platf::capture_e::ok;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
      }
    }

    /** @brief Allocate safe system-memory pixels for the real software encoder. */
    std::shared_ptr<platf::img_t> alloc_img() override {
      struct image_t: platf::img_t {
        std::vector<uint8_t> pixels;  ///< Owned BGR0 frame.
      };

      auto image = std::make_shared<image_t>();
      image->width = width;
      image->height = height;
      image->pixel_pitch = 4;
      image->row_pitch = width * 4;
      image->pixels.resize(width * height * 4, 100);
      image->data = image->pixels.data();
      return image;
    }

    /** @brief The allocated image already contains a valid synthetic physical frame. */
    int dummy_img(platf::img_t *) override {
      return 0;
    }

    /** @brief Select the production BGR0 software converter. */
    std::unique_ptr<platf::avcodec_encode_device_t> make_avcodec_encode_device(platf::pix_fmt_e) override {
      return std::make_unique<platf::avcodec_encode_device_t>();
    }
  };
}  // namespace

TEST(KwinRecoveryNestedTest, PromotesThroughCommonCaptureReinitialization) {
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  const auto mode = lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_RECOVERY");
  if (mode.empty() || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP() << "Requires the private late-compositor harness";
  }
  input::testing::set_platform_input({});
  ASSERT_TRUE(gladLoaderLoadEGL(nullptr));
  const auto saved = config::video;
  std::atomic_int opened = 0;
  platf::testing::fallback_display = [&] {
    ++opened;
    return std::make_shared<recovery_fallback_t>();
  };
  platf::testing::reject_virtual = true;
  video::testing::force_sync_capture = mode == "sync";
  const auto restore = util::fail_guard([&] {
    config::video = saved;
    platf::testing::fallback_display = {};
    platf::testing::reject_virtual = false;
    video::testing::force_sync_capture = false;
  });
  config::video.capture = "kwin";
  config::video.virtual_display = true;
  config::video.virtual_display_mode = "exclusive";
  config::video.virtual_display_scale = 150;
  config::video.encoder = "software";
  config::video.hevc_mode = 1;
  config::video.av1_mode = 1;
  ASSERT_EQ(video::probe_encoders(), 0);
  opened = 0;
  video::config_t client {};
  client.width = 2880;
  client.height = 1800;
  client.framerate = 120;
  client.bitrate = 12000;
  client.slicesPerFrame = 1;
  client.numRefFrames = 1;
  client.resize = std::make_shared<stream_resize::state_t>(client.width, client.height);
  const auto mailbox = std::make_shared<safe::mail_raw_t>();
  const auto shutdown = mailbox->event<bool>(mail::shutdown);
  const auto geometry = mailbox->event<input::touch_port_t>(mail::touch_port);
  const auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
  while (packets->peek()) {
    packets->pop();
  }
  std::jthread capture([&] {
    video::capture(mailbox, client, nullptr);
  });
  const auto stop = util::fail_guard([&] {
    kwin::exclusive_t::instance().session_stopping(false);
    shutdown->raise(true);
    if (capture.joinable()) {
      capture.join();
    }
  });
  size_t frames = 0;
  bool promoted = false;
  bool post_idr = false;
  auto last_packet = std::chrono::steady_clock::now();
  std::chrono::milliseconds max_packet_gap {0};
  const auto started = std::chrono::steady_clock::now();
  const auto duration = mode == "absent" || mode == "cancel" ? std::chrono::seconds(2) : std::chrono::seconds(18);
  while (!shutdown->peek() && std::chrono::steady_clock::now() - started < duration) {
    auto packet = packets->pop(std::chrono::milliseconds(100));
    if (!packet) {
      continue;
    }
    ++frames;
    const auto packet_time = std::chrono::steady_clock::now();
    max_packet_gap = std::max(max_packet_gap, std::chrono::duration_cast<std::chrono::milliseconds>(packet_time - last_packet));
    last_packet = packet_time;
    if (frames == 1) {
      platf::testing::reject_virtual = mode == "failed";
      std::ofstream(std::filesystem::path(runtime) / "fallback-ready") << "physical frames available";
    }
    if (std::filesystem::exists(std::filesystem::path(runtime) / "socket-only") && frames > 5) {
      EXPECT_EQ(opened.load(), 1);
      std::ofstream(std::filesystem::path(runtime) / "socket-observed") << frames;
    }
    if (std::filesystem::exists(std::filesystem::path(runtime) / "kwin-ready") && frames > 15) {
      EXPECT_EQ(opened.load(), 1);
      std::ofstream(std::filesystem::path(runtime) / "shell-observed") << frames;
    }
    // The real encoder publishes updated input geometry only after reinitialization.
    if (geometry->peek()) {
      const auto port = *geometry->view();
      promoted = port.env_width == 2880 && port.env_height == 1800;
      if (promoted) {
        EXPECT_EQ(port.env_width, 2880);
        EXPECT_EQ(port.env_height, 1800);
        EXPECT_EQ(port.env_logical_width, 1920);
        EXPECT_EQ(port.env_logical_height, 1200);
        EXPECT_FLOAT_EQ(port.client_offsetX, 0);
        EXPECT_FLOAT_EQ(port.client_offsetY, 0);
        EXPECT_FLOAT_EQ(port.scalar_tpcoords, 1.5);
      }
    }
    if (promoted && packet->is_idr()) {
      std::ofstream frame(std::filesystem::path(runtime) / "recovery-idr.h264", std::ios::binary);
      frame.write(reinterpret_cast<const char *>(packet->data()), packet->data_size());
      post_idr = true;
      const auto snapshot = std::filesystem::path(lizardbyte::common::get_env("XDG_STATE_HOME")) / "porta/kwin-exclusive.json";
      std::ifstream original(snapshot);
      const auto state = nlohmann::json::parse(original);
      EXPECT_TRUE(state["plasma"].is_object());
      EXPECT_EQ(state["plasma"]["desktops"].size(), 2);
      // A valid panel-less layout can also occur while first-run Plasma creates
      // its default panel. The harness checks every panel present in this snapshot.
      EXPECT_TRUE(state["plasma"]["panels"].is_array());
      std::ofstream(std::filesystem::path(runtime).parent_path() / "recovery-original.json") << state.dump(2);
      if (mode != "sync") {
        client.resize->offer({1, 2880, 1800});
        EXPECT_TRUE(client.resize->needs_capture());
      }
      break;
    }
    if (mode == "failed" && opened.load() == 2 && frames > 30) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      EXPECT_EQ(opened.load(), 2);
      break;
    }
  }
  EXPECT_FALSE(shutdown->peek());
  EXPECT_GT(frames, 1);
  if (mode == "success" || mode == "sync") {
    EXPECT_TRUE(promoted);
    EXPECT_TRUE(post_idr);
  } else {
    EXPECT_FALSE(promoted);
    EXPECT_EQ(opened.load(), mode == "failed" ? 2 : 1);
  }
  const auto disconnect = std::chrono::steady_clock::now();
  kwin::exclusive_t::instance().session_stopping(false);
  shutdown->raise(true);
  capture.join();
  const auto cancelled = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - disconnect).count();
  EXPECT_LT(cancelled, 2000);
  platf::display_recovery_t idle;
  const auto polling = std::chrono::steady_clock::now();
  for (size_t i = 0; i < 1000000; ++i) {
    static_cast<void>(idle.ready());
  }
  const auto polling_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - polling).count() / 1000000.0;
  std::ofstream evidence(std::filesystem::path(runtime).parent_path() / "recovery.log");
  evidence << "mode=" << mode << " frames=" << frames << " fallback_opens=" << opened << " promoted=" << promoted
           << " idr=" << post_idr << " disconnect_ms=" << cancelled << " max_packet_gap_ms=" << max_packet_gap.count()
           << " readiness_load_ns=" << polling_ns << " elapsed_ms="
           << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count() << std::endl;
}

TEST(KwinLatencyNestedTest, CaptureEncodeAndSend) {
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_LATENCY") != "1" || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP() << "Requires the isolated latency harness";
  }
  input::testing::set_platform_input({});
  const auto saved = config::video;
  const auto restore = util::fail_guard([&] {
    config::video = saved;
  });
  config::video.capture = "kwin";
  config::video.virtual_display = true;
  config::video.virtual_display_mode = "exclusive";
  config::video.virtual_display_scale = 100;
  config::video.encoder = "nvenc";
  config::video.hevc_mode = 2;
  config::video.av1_mode = 1;
  config::video.nv_legacy.preset = "p1";
  config::video.nv_legacy.multipass = lizardbyte::common::get_env("SUNSHINE_TEST_ONEPASS") == "1" ? 0 : 1;
  config::video.nv_legacy.spatial_aq = 0;
  const auto platform = platf::init();
  ASSERT_TRUE(platform);
  ASSERT_EQ(video::probe_encoders(), 0);
  video::config_t client {};
  client.width = 2880;
  client.height = 1800;
  client.framerate = std::stoi(lizardbyte::common::get_env("SUNSHINE_TEST_FPS"));
  client.bitrate = 40000;
  client.videoFormat = 1;
  client.slicesPerFrame = 1;
  client.numRefFrames = 1;
  boost::asio::io_context io;
  using udp = boost::asio::ip::udp;
  const auto loopback = boost::asio::ip::address_v4::loopback();
  udp::socket receiver(io, udp::endpoint(loopback, 0));
  receiver.non_blocking(true);
  udp::socket sender(io, udp::endpoint(loopback, 0));
  auto session = stream::testing::loopback_video_session(receiver.local_endpoint());
  BOOST_LOG(info) << "LATENCY_PORTS sender=" << sender.local_endpoint().port() << " receiver=" << receiver.local_endpoint().port();
  const auto mailbox = std::make_shared<safe::mail_raw_t>();
  const auto shutdown = mailbox->event<bool>(mail::shutdown);
  const auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
  mail::man->event<bool>(mail::broadcast_shutdown)->reset();
  std::jthread network([&] {
    stream::videoBroadcastThread(sender);
  });
  std::jthread capture([&] {
    video::capture(mailbox, client, session.get());
  });
  const auto stop = util::fail_guard([&] {
    kwin::exclusive_t::instance().session_stopping(false);
    shutdown->raise(true);
    capture.join();
    packets->stop();
    network.join();
  });
  const auto duration = lizardbyte::common::get_env("SUNSHINE_TEST_DURATION");
  const auto seconds = duration.empty() ? 18 : std::clamp(std::stoi(duration), 18, 45);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  size_t received = 0;
  std::array<char, 65536> buffer;
  while (!shutdown->peek() && std::chrono::steady_clock::now() < deadline) {
    boost::system::error_code error;
    receiver.receive(boost::asio::buffer(buffer), 0, error);
    if (!error) {
      ++received;
    } else if (error == boost::asio::error::would_block) {
      std::this_thread::sleep_for(std::chrono::microseconds(100));
    } else {
      FAIL() << error.message();
    }
  }
  EXPECT_GT(received, 100);
  EXPECT_FALSE(shutdown->peek());
  BOOST_LOG(info) << "LATENCY_RECEIVED datagrams=" << received;
}

TEST(KwinStaticIdleNestedTest, RecordsWireBytesAndChangeLatency) {
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_STATIC_IDLE") != "1" || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP() << "Requires the isolated static-idle harness";
  }
  const bool static_idle = lizardbyte::common::get_env("SUNSHINE_TEST_STATIC_IDLE") == "1";
  input::testing::set_platform_input({});
  const auto saved = config::video;
  const auto restore = util::fail_guard([&] {
    config::video = saved;
  });
  // Torre's live settings for the Galaxy client: KWin virtual output, AV1 NVENC p1.
  config::video.capture = "kwin";
  config::video.virtual_display = true;
  config::video.virtual_display_mode = "exclusive";
  config::video.virtual_display_scale = 100;
  config::video.encoder = "nvenc";
  config::video.hevc_mode = 2;
  config::video.av1_mode = 2;
  config::video.nv_legacy.preset = "p1";
  config::video.nv_legacy.spatial_aq = 0;
  const auto platform = platf::init();
  ASSERT_TRUE(platform);
  ASSERT_EQ(video::probe_encoders(), 0);
  video::config_t client {};
  client.width = 2880;
  client.height = 1800;
  client.framerate = 120;
  client.bitrate = 80000;
  client.videoFormat = 2;
  client.slicesPerFrame = 1;
  client.numRefFrames = 1;
  client.static_idle = static_idle;
  boost::asio::io_context io;
  using udp = boost::asio::ip::udp;
  const auto loopback = boost::asio::ip::address_v4::loopback();
  udp::socket receiver(io, udp::endpoint(loopback, 0));
  receiver.non_blocking(true);
  receiver.set_option(boost::asio::socket_base::receive_buffer_size(8 << 20));
  udp::socket sender(io, udp::endpoint(loopback, 0));
  auto session = stream::testing::loopback_video_session(receiver.local_endpoint(), static_idle);
  const auto mailbox = std::make_shared<safe::mail_raw_t>();
  const auto shutdown = mailbox->event<bool>(mail::shutdown);
  const auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
  mail::man->event<bool>(mail::broadcast_shutdown)->reset();
  std::jthread network([&] {
    stream::videoBroadcastThread(sender);
  });
  std::jthread capture([&] {
    video::capture(mailbox, client, session.get());
  });
  const auto stop = util::fail_guard([&] {
    kwin::exclusive_t::instance().session_stopping(false);
    shutdown->raise(true);
    capture.join();
    packets->stop();
    network.join();
  });
  // One row per datagram: monotonic arrival, UDP payload bytes, RTP sequence, frame index.
  std::ofstream csv("datagrams.csv");
  csv << "arrival_ns,bytes,seq,frame\n";
  const auto duration = lizardbyte::common::get_env("SUNSHINE_TEST_DURATION");
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(duration.empty() ? 40 : std::stoi(duration));
  std::array<unsigned char, 65536> buffer;
  size_t received = 0;
  while (!shutdown->peek() && std::chrono::steady_clock::now() < deadline) {
    boost::system::error_code error;
    const auto size = receiver.receive(boost::asio::buffer(buffer), 0, error);
    if (!error) {
      const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
      ASSERT_GE(size, 24u);
      const unsigned seq = buffer[2] << 8 | buffer[3];
      const unsigned frame = buffer[20] | buffer[21] << 8 | buffer[22] << 16 | (unsigned) buffer[23] << 24;
      csv << now << ',' << size << ',' << seq << ',' << frame << '\n';
      ++received;
    } else if (error == boost::asio::error::would_block) {
      std::this_thread::sleep_for(std::chrono::microseconds(50));
    } else {
      FAIL() << error.message();
    }
  }
  EXPECT_GT(received, 100);
  EXPECT_FALSE(shutdown->peek());
  BOOST_LOG(info) << "STATIC_IDLE_RECEIVED datagrams=" << received << " static_idle=" << static_idle;
}

TEST(KwinRecoveryTest, AbsentDesktopKeepsPhysicalCaptureAndStartupProbes) {
  const auto saved = config::video;
  const auto *wayland = std::getenv("WAYLAND_DISPLAY");
  const auto environment = wayland ? std::optional<std::string>(wayland) : std::nullopt;
  int opened = 0;
  platf::testing::fallback_display = [&] {
    ++opened;
    return std::make_shared<recovery_fallback_t>();
  };
  platf::testing::reject_virtual = true;
  lizardbyte::common::set_env("WAYLAND_DISPLAY", "/nonexistent-porta-test-socket");
  const auto restore = util::fail_guard([&] {
    config::video = saved;
    if (environment) {
      lizardbyte::common::set_env("WAYLAND_DISPLAY", *environment);
    } else {
      lizardbyte::common::unset_env("WAYLAND_DISPLAY");
    }
    platf::testing::fallback_display = {};
    platf::testing::reject_virtual = false;
  });
  config::video.virtual_display = true;
  config::video.virtual_display_mode = "exclusive";
  video::config_t client {};
  client.client_stream = true;
  EXPECT_TRUE(platf::display(platf::mem_type_e::system, "", client));
  client.client_stream = false;
  EXPECT_TRUE(platf::display(platf::mem_type_e::system, "", client));
  client.client_stream = true;
  config::video.virtual_display = false;
  EXPECT_TRUE(platf::display(platf::mem_type_e::system, "", client));
  EXPECT_EQ(opened, 3);
}

TEST(KwinCaptureReconnectNestedTest, PendingWindowsPermitNativeCaptureWithoutPhysicalFallback) {
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_PENDING_RECOVERY") != "1" || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP() << "Requires the isolated persistent-window recovery fixture";
  }
  input::testing::set_platform_input({});
  const auto saved = config::video;
  int opened = 0;
  platf::testing::fallback_display = [&] {
    ++opened;
    return std::make_shared<recovery_fallback_t>();
  };
  const auto restore = util::fail_guard([&] {
    config::video = saved;
    platf::testing::fallback_display = {};
    platf::testing::reject_virtual = false;
  });
  config::video.virtual_display = true;
  config::video.virtual_display_mode = "exclusive";
  config::video.virtual_display_scale = 140;
  config::video.virtual_display_restore_delay = 1;
  config::video.capture = "kwin";
  const auto platform = platf::init();
  ASSERT_TRUE(platform);
  video::config_t client {};
  client.width = 2880;
  client.height = 1800;
  client.framerate = 60;
  client.client_stream = true;
  // A ready Plasma desktop must fail clearly on an unrelated virtual error.
  platf::testing::reject_virtual = true;
  EXPECT_FALSE(platf::display(platf::mem_type_e::system, "", client));
  EXPECT_EQ(opened, 0);
  platf::testing::reject_virtual = false;
  auto display = platf::display(platf::mem_type_e::system, "", client);
  ASSERT_TRUE(display);
  auto frame = [&] {
    bool cursor = false;
    bool captured = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    const auto status = display->capture([&](std::shared_ptr<platf::img_t> &&image, bool valid) {
      captured = valid && image && image->width == 2880 && image->height == 1800;
      return !captured && std::chrono::steady_clock::now() < deadline;
    },
                                         [&](std::shared_ptr<platf::img_t> &image) {
                                           image = display->alloc_img();
                                           return image != nullptr;
                                         },
                                         &cursor);
    return std::pair {status, captured};
  };
  auto captured = frame();
  if (captured.first == platf::capture_e::reinit) {
    // Follow the capture contract once when initial PipeWire negotiation
    // invalidates its consumer; the owned output remains parked for resume.
    display.reset();
    display = platf::display(platf::mem_type_e::system, "", client);
    ASSERT_TRUE(display);
    captured = frame();
  }
  EXPECT_EQ(captured.first, platf::capture_e::ok);
  EXPECT_TRUE(captured.second);
  EXPECT_EQ(opened, 0);
  const auto names = platf::kwin_display_names();
  EXPECT_TRUE(std::ranges::any_of(names, [](const auto &name) {
    return name.starts_with("Virtual-Porta-" + std::to_string(getpid()) + "-");
  }));
  config::video.virtual_display_restore_delay = 0;
  display.reset();
}

TEST(KwinCaptureReconnectNestedTest, RetainsRealScreencastAndNegotiatesPortraitFrames) {
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_CAPTURE_RECONNECT") != "1" || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP() << "Requires the isolated nested-KWin test harness";
  }
  // No input backend is ever allocated in this separate test process. The
  // production cursor-position call therefore cannot reach a shared uinput seat.
  input::testing::set_platform_input({});
  const auto saved = config::video;
  const auto restore = util::fail_guard([&] {
    config::video = saved;
  });
  config::video.capture = "kwin";
  config::video.virtual_display = true;
  config::video.virtual_display_mode = "exclusive";
  config::video.virtual_display_scale = 100;
  config::video.virtual_display_restore_delay = 1;
  const auto platform = platf::init();
  ASSERT_TRUE(platform);
  video::config_t client {};
  client.width = 3120;
  client.height = 1440;
  client.framerate = 60;
  client.client_stream = true;
  auto owned_names = [] {
    auto names = platf::kwin_display_names();
    std::erase_if(names, [](const auto &name) {
      return !name.starts_with("Virtual-Porta-");
    });
    return names;
  };
  auto frame = [](const std::shared_ptr<platf::display_t> &display, int width, int height) {
    bool cursor = false;
    bool captured = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    const auto status = display->capture(
      [&](std::shared_ptr<platf::img_t> &&image, bool valid) {
        captured = valid && image && image->width == width && image->height == height;
        return !captured && std::chrono::steady_clock::now() < deadline;
      },
      [&](std::shared_ptr<platf::img_t> &image) {
        image = display->alloc_img();
        return image != nullptr;
      },
      &cursor
    );
    return std::pair {status, captured};
  };
  auto display = platf::kwin_display(platf::mem_type_e::system, "", client);
  ASSERT_TRUE(display);
  const auto first = frame(display, 3120, 1440);
  ASSERT_EQ(first.first, platf::capture_e::ok);
  ASSERT_TRUE(first.second);
  const auto landscape = owned_names();
  ASSERT_EQ(landscape.size(), 1);
  display.reset();
  client.width = 1440;
  client.height = 3120;
  client.virtual_display_scale = 250;
  display = platf::kwin_display(platf::mem_type_e::system, "", client);
  ASSERT_TRUE(display);
  auto portrait = frame(display, 1440, 3120);
  if (portrait.first == platf::capture_e::reinit) {
    // PipeWire can first announce the old format, then invalidate it when KWin
    // publishes the resized source. Follow the same reinit contract as video.cpp.
    display.reset();
    display = platf::kwin_display(platf::mem_type_e::system, "", client);
    ASSERT_TRUE(display);
    portrait = frame(display, 1440, 3120);
  }
  ASSERT_EQ(portrait.first, platf::capture_e::ok);
  ASSERT_TRUE(portrait.second);
  EXPECT_EQ(display->width, 1440);
  EXPECT_EQ(display->height, 3120);
  EXPECT_EQ(display->logical_width, 576);
  EXPECT_EQ(display->logical_height, 1248);
  EXPECT_EQ(config::video.virtual_display_scale, 100);
  EXPECT_EQ(owned_names(), landscape);
  display.reset();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!owned_names().empty() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  EXPECT_TRUE(owned_names().empty());
}

TEST(KwinCaptureReconnectNestedTest, ResizesCaptureAndEncoderWithoutEndingSession) {
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_CAPTURE_RECONNECT") != "1" || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP() << "Requires the isolated nested-KWin test harness";
  }
  input::testing::set_platform_input({});
  const auto saved = config::video;
  const auto restore = util::fail_guard([&] {
    config::video = saved;
  });
  config::video.capture = "kwin";
  config::video.virtual_display = true;
  config::video.virtual_display_mode = "exclusive";
  config::video.virtual_display_scale = 100;
  config::video.encoder = "software";
  config::video.hevc_mode = 1;
  config::video.av1_mode = 1;
  const auto platform = platf::init();
  ASSERT_TRUE(platform);
  ASSERT_EQ(video::probe_encoders(), 0);
  ASSERT_TRUE(video::resize_supported());
  video::config_t client {};
  client.width = 1280;
  client.height = 720;
  client.framerate = 30;
  client.bitrate = 5000;
  client.slicesPerFrame = 1;
  client.numRefFrames = 1;
  client.resize = std::make_shared<stream_resize::state_t>(client.width, client.height);
  const auto mailbox = std::make_shared<safe::mail_raw_t>();
  const auto shutdown = mailbox->event<bool>(mail::shutdown);
  const auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
  while (packets->peek()) {
    packets->pop();
  }
  std::jthread thread([&] {
    video::capture(mailbox, client, nullptr);
  });
  const auto stop = util::fail_guard([&] {
    kwin::exclusive_t::instance().session_stopping(false);
    shutdown->raise(true);
    if (thread.joinable()) {
      thread.join();
    }
  });
  auto next_frame = [&](int width, int height) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!shutdown->peek() && std::chrono::steady_clock::now() < deadline) {
      auto packet = packets->pop(std::chrono::milliseconds(100));
      if (!packet) {
        continue;
      }
      if (!packet->is_idr()) {
        continue;
      }
      const auto path = std::filesystem::path(runtime) / ("resize-idr-" + std::to_string(width) + "x" + std::to_string(height) + ".h264");
      {
        std::ofstream sample(path, std::ios::binary);
        sample.write(reinterpret_cast<const char *>(packet->data()), packet->data_size());
      }
      namespace bp = boost::process::v1;
      bp::ipstream output;
      bp::child probe(bp::search_path("ffprobe"), bp::args(std::vector<std::string> {"-v", "error", "-show_entries", "frame=key_frame,width,height", "-read_intervals", "%+#1", "-of", "json", path.string()}), bp::std_out > output, bp::std_err > bp::null);
      if (!probe.wait_for(std::chrono::seconds(2))) {
        probe.terminate();
        probe.wait();
        return false;
      }
      const auto decoded = nlohmann::json::parse(output, nullptr, false);
      if (probe.exit_code() == 0 && decoded.is_object() && decoded.contains("frames") && !decoded["frames"].empty()) {
        const auto &first = decoded["frames"][0];
        if (first.value("width", 0) == width && first.value("height", 0) == height && first.value("key_frame", 0) == 1) {
          return true;
        }
      }
    }
    return false;
  };
  ASSERT_TRUE(next_frame(1280, 720));
  auto owned = [] {
    auto names = platf::kwin_display_names();
    std::erase_if(names, [](const auto &name) {
      return !name.starts_with("Virtual-Porta-");
    });
    return names;
  };
  const auto names = owned();
  ASSERT_EQ(names.size(), 1);
  std::ofstream evidence(std::filesystem::path(runtime).parent_path() / "in-session-resize.log");
  for (const auto request : {stream_resize::request_t {1, 720, 1280}, {3, 1280, 720}, {4, 1440, 3120}}) {
    const auto started = std::chrono::steady_clock::now();
    if (request.sequence == 3) {
      client.resize->offer({2, 640, 480});
    }
    client.resize->offer(request);
    std::optional<stream_resize::result_t> result;
    while (!shutdown->peek() && std::chrono::steady_clock::now() - started < std::chrono::seconds(4)) {
      result = client.resize->take_result();
      if (result && result->mode.sequence == request.sequence) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ASSERT_TRUE(result) << "Resize result timed out";
    ASSERT_EQ(result->mode.sequence, request.sequence);
    ASSERT_FALSE(result->failed);
    EXPECT_EQ(result->mode.width, request.width);
    EXPECT_EQ(result->mode.height, request.height);
    ASSERT_TRUE(next_frame(request.width, request.height));
    EXPECT_FALSE(shutdown->peek());
    EXPECT_EQ(owned(), names);
    const auto port = mailbox->event<input::touch_port_t>(mail::touch_port)->pop(std::chrono::milliseconds(100));
    ASSERT_TRUE(port);
    EXPECT_EQ(port->width, request.width);
    EXPECT_EQ(port->height, request.height);
    evidence << "IN_SESSION_RESIZE sequence=" << request.sequence << " size=" << request.width << 'x' << request.height
             << " IDR=1 elapsed_ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count() << std::endl;
  }
  // Fail the first KScreen readback only after the requested mode actually
  // changed. The shim, output and sentinel all live in this private session.
  const auto original_path = lizardbyte::common::get_env("PATH");
  const auto real_doctor = boost::process::v1::search_path("kscreen-doctor").string();
  const auto shim_dir = std::filesystem::path(runtime) / "resize-shim";
  std::filesystem::create_directories(shim_dir);
  const auto shim = shim_dir / "kscreen-doctor";
  const auto sentinel = shim_dir / "fail-once";
  {
    std::ofstream script(shim);
    script << "#!/usr/bin/python3\nimport json, subprocess, sys\nfrom pathlib import Path\nreal=" << nlohmann::json(real_doctor).dump() << R"(
result=subprocess.run([real, *sys.argv[1:]], capture_output=True)
flag=Path(__file__).with_name('fail-once')
if result.returncode == 0 and sys.argv[1:] == ['-j'] and flag.exists():
    for output in json.loads(result.stdout)['outputs']:
        if not output['name'].startswith('Virtual-Porta-'): continue
        mode=next(m for m in output['modes'] if m['id'] == output['currentModeId'])
        if mode['size'] == {'width':1024, 'height':768}:
            flag.unlink()
            sys.exit(1)
sys.stdout.buffer.write(result.stdout)
sys.stderr.buffer.write(result.stderr)
sys.exit(result.returncode)
)";
    std::ofstream arm(sentinel);
  }
  std::filesystem::permissions(shim, std::filesystem::perms::owner_all);
  const auto restore_path = util::fail_guard([&] {
    setenv("PATH", original_path.c_str(), 1);
  });
  ASSERT_EQ(setenv("PATH", (shim_dir.string() + ":" + original_path).c_str(), 1), 0);
  const auto failure_started = std::chrono::steady_clock::now();
  client.resize->offer({5, 1024, 768});
  std::optional<stream_resize::result_t> rolled_back;
  while (std::chrono::steady_clock::now() - failure_started < std::chrono::seconds(4)) {
    rolled_back = client.resize->take_result();
    if (rolled_back) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_FALSE(std::filesystem::exists(sentinel)) << "Failure injection never reached the changed mode";
  ASSERT_TRUE(rolled_back);
  EXPECT_TRUE(rolled_back->failed);
  EXPECT_EQ(rolled_back->mode.sequence, 5);
  EXPECT_EQ(rolled_back->mode.width, 1440);
  EXPECT_EQ(rolled_back->mode.height, 3120);
  ASSERT_TRUE(next_frame(1440, 3120));
  EXPECT_EQ(owned(), names);
  EXPECT_FALSE(shutdown->peek());
  evidence << "IN_SESSION_ROLLBACK status=1 size=1440x3120 IDR=1 elapsed_ms="
           << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - failure_started).count() << std::endl;
  // Exercise a resized encoder that constructs successfully but fails its
  // first frame. The control loop's fatal-error mailbox must remain empty.
  video::testing::fail_first_encode_width = 1024;
  const auto disarm = util::fail_guard([] {
    video::testing::fail_first_encode_width = 0;
  });
  client.resize->offer({6, 1024, 768});
  const auto encoding_failure_started = std::chrono::steady_clock::now();
  std::optional<stream_resize::result_t> encoder_rollback;
  while (std::chrono::steady_clock::now() - encoding_failure_started < std::chrono::seconds(5)) {
    encoder_rollback = client.resize->take_result();
    if (encoder_rollback) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_EQ(video::testing::fail_first_encode_width.load(), 0);
  ASSERT_TRUE(encoder_rollback);
  EXPECT_TRUE(encoder_rollback->failed);
  EXPECT_EQ(encoder_rollback->mode.sequence, 6);
  EXPECT_EQ(encoder_rollback->mode.width, 1440);
  EXPECT_EQ(encoder_rollback->mode.height, 3120);
  EXPECT_FALSE(mailbox->event<std::uint32_t>(mail::video_error)->peek());
  ASSERT_TRUE(next_frame(1440, 3120));
  EXPECT_FALSE(shutdown->peek());
  evidence << "IN_SESSION_FIRST_ENCODE_ROLLBACK control_fatal_error=0 size=1440x3120 IDR=1" << std::endl;
  client.resize->offer({7, 257, 1280});
  const auto rejected = client.resize->take_result();
  ASSERT_TRUE(rejected);
  EXPECT_TRUE(rejected->failed);
  EXPECT_EQ(rejected->mode.width, 1440);
  EXPECT_EQ(rejected->mode.height, 3120);

  auto second_client = client;
  second_client.width = 1440;
  second_client.height = 3120;
  second_client.resize = std::make_shared<stream_resize::state_t>(1440, 3120);
  const auto second_mailbox = std::make_shared<safe::mail_raw_t>();
  const auto second_shutdown = second_mailbox->event<bool>(mail::shutdown);
  std::jthread second([&] {
    video::capture(second_mailbox, second_client, second_mailbox.get());
  });
  const auto stop_second = util::fail_guard([&] {
    second_shutdown->raise(true);
    if (second.joinable()) {
      second.join();
    }
  });
  bool second_frame = false;
  const auto second_started = std::chrono::steady_clock::now();
  while (std::chrono::steady_clock::now() - second_started < std::chrono::seconds(5)) {
    auto packet = packets->pop(std::chrono::milliseconds(100));
    // A fresh encoder can emit its dummy IDR before its capture context joins.
    // Only a timestamped captured frame proves that membership was processed.
    if (packet && packet->channel_data == second_mailbox.get() && packet->frame_timestamp) {
      second_frame = true;
      break;
    }
  }
  ASSERT_TRUE(second_frame);
  client.resize->offer({8, 720, 1280});
  auto shared_rejection = client.resize->take_result();
  ASSERT_TRUE(shared_rejection);
  EXPECT_TRUE(shared_rejection->failed);
  second_shutdown->raise(true);
  second.join();
  // One capture callback removes the stopped viewer and recomputes eligibility.
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  client.resize->offer({9, 1280, 720});
  const auto sole_started = std::chrono::steady_clock::now();
  std::optional<stream_resize::result_t> sole_result;
  while (std::chrono::steady_clock::now() - sole_started < std::chrono::seconds(5)) {
    sole_result = client.resize->take_result();
    if (sole_result) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_TRUE(sole_result);
  EXPECT_FALSE(sole_result->failed);
  EXPECT_EQ(sole_result->mode.width, 1280);
  EXPECT_EQ(sole_result->mode.height, 720);
  ASSERT_TRUE(next_frame(1280, 720));
  evidence << "IN_SESSION_SECOND_VIEWER_LEFT resize_eligible=1 IDR=1" << std::endl;

  client.resize->offer({10, 720, 1280});
  const auto waiting = std::chrono::steady_clock::now();
  while (client.resize->needs_capture() && std::chrono::steady_clock::now() - waiting < std::chrono::seconds(1)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  const auto stopping = std::chrono::steady_clock::now();
  kwin::exclusive_t::instance().session_stopping(false);
  shutdown->raise(true);
  thread.join();
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - stopping);
  EXPECT_LT(elapsed, std::chrono::seconds(10));
  evidence << "IN_SESSION_DISCONNECT_DURING_RESIZE elapsed_ms=" << elapsed.count() << std::endl;
}

namespace kwin {
  /** @brief Construct independent leases with socket guardians, without desktop access. */
  class exclusive_test_peer {
  public:
    /** @brief Install a socket factory before the first stream or display request. */
    static std::unique_ptr<exclusive_t> make(std::function<int()> channel) {
      auto lease = std::unique_ptr<exclusive_t>(new exclusive_t);
      std::scoped_lock lock(lease->mutex, lease->io_mutex);
      lease->test_channel = std::move(channel);
      return lease;
    }

    /** @brief Observe whether the worker has consumed its pending effects request. */
    static bool effects_pending(exclusive_t &lease) {
      return lease.effects_dirty.load();
    }

    /** @brief Read the recovery latch after all serialized guardian I/O completes. */
    static bool deferred(exclusive_t &lease) {
      std::scoped_lock lock(lease.mutex, lease.io_mutex);
      return lease.recovery_deferred;
    }
  };
}  // namespace kwin

/** @brief Exercise the native worker against private socket guardians only. */
class KwinEffectsWorkerTest: public ::testing::TestWithParam<std::string> {
protected:
  /** @brief Preserve Wayland discovery while preventing any real guardian launch. */
  void SetUp() override {
    if (const auto value = std::getenv("WAYLAND_DISPLAY")) {
      saved_wayland = value;
    }
    setenv("WAYLAND_DISPLAY", "kwin-effects-regression-no-socket", 1);
    lease = kwin::exclusive_test_peer::make([this] {
      int sockets[2];
      if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) != 0) {
        throw std::runtime_error("Cannot create fake guardian socket");
      }
      ++connections;
      guardians.emplace_back([this, socket = sockets[1]] {
        std::string line;
        char byte;
        while (recv(socket, &byte, 1, 0) == 1) {
          if (byte != '\n') {
            line += byte;
            continue;
          }
          const auto command = nlohmann::json::parse(std::exchange(line, {}));
          const auto action = command.at("action").get<std::string>();
          std::unique_lock lock(gate);
          if (action == "effects" && command.at("sessions") != 0) {
            ++effects_requests;
            received.notify_all();
            received.wait(lock, [this] {
              return !stall_effects;
            });
          }
          if (action == "restore-outputs") {
            ++restore_requests;
            received.notify_all();
            received.wait(lock, [this] {
              return !stall_restore;
            });
          }
          actions.push_back(action);
          if (action == exit_action) {
            exit_action.clear();
            break;
          }
          const bool closing = session_closing;
          const bool ok = action != fail_action;
          lock.unlock();
          const auto response = nlohmann::json {{"ok", ok}, {"session_closing", closing}, {"request_id", command.at("request_id")}}.dump() + "\n";
          if (send(socket, response.data(), response.size(), MSG_NOSIGNAL) < 0) {
            break;
          }
        }
        close(socket);
      });
      return sockets[0];
    });
  }

  /** @brief Release stalled I/O, join the lease and reap only fixture-owned threads. */
  void TearDown() override {
    release();
    if (lease) {
      lease->stream_stopped();
      lease.reset();
    }
    for (auto &guardian : guardians) {
      guardian.join();
    }
    if (saved_wayland) {
      setenv("WAYLAND_DISPLAY", saved_wayland->c_str(), 1);
    } else {
      unsetenv("WAYLAND_DISPLAY");
    }
  }

  /** @brief Wait for a numbered active-stream policy request. */
  bool wait_effects(unsigned count) {
    std::unique_lock lock(gate);
    return received.wait_for(lock, std::chrono::seconds(3), [&] {
      return effects_requests >= count;
    });
  }

  /** @brief Allow the stalled guardian to acknowledge its request. */
  void release() {
    std::lock_guard lock(gate);
    stall_effects = false;
    stall_restore = false;
    received.notify_all();
  }

  bool stall_restore = false;  ///< Hold physical restore at an acknowledged command boundary.
  unsigned restore_requests = 0;  ///< Restore commands observed by the barrier.
  std::optional<std::string> saved_wayland;  ///< Original process discovery setting.
  std::unique_ptr<kwin::exclusive_t> lease;  ///< Independent native worker under test.
  std::vector<std::thread> guardians;  ///< Private socket responders joined after lease exit.
  std::mutex gate;  ///< Protects fake guardian behavior and observations.
  std::condition_variable received;  ///< Signals arrival and release of effect requests.
  unsigned effects_requests = 0;  ///< Number of active-stream requests observed.
  std::atomic_uint connections = 0;  ///< Number of guardian connections opened.
  bool stall_effects = false;  ///< Hold an effects reply until teardown has been measured.
  std::string exit_action;  ///< Close the lifeline once instead of acknowledging this command.
  bool session_closing = false;  ///< Emulate the guardian detecting a disappearing desktop.
  std::string fail_action;  ///< Guardian command to reject for fallback tests.
  std::vector<std::string> actions;  ///< Accepted command order for display recovery assertions.
};

TEST_F(KwinEffectsWorkerTest, TeardownDoesNotWaitForStalledEffectsRequest) {
  auto output = std::make_shared<int>(42);
  ASSERT_TRUE(lease->prepare(output.get()));
  ASSERT_TRUE(lease->begin(output.get(), "private-output"));
  {
    std::lock_guard lock(gate);
    stall_effects = true;
  }
  lease->stream_started(true);
  ASSERT_TRUE(wait_effects(1));
  auto teardown = std::async(std::launch::async, [&] {
    lease->session_stopping(false);
    lease->finish(std::move(output), 5);
  });
  const auto ready = teardown.wait_for(std::chrono::milliseconds(200));
  release();  // Always unblock the fixture, even if the regression returns.
  EXPECT_EQ(ready, std::future_status::ready);
  teardown.get();
  lease->stream_stopped();
  lease.reset();
  const auto outputs = std::find(actions.begin(), actions.end(), "restore-outputs");
  const auto windows = std::find(actions.begin(), actions.end(), "restore");
  ASSERT_NE(outputs, actions.end());
  ASSERT_NE(windows, actions.end());
  EXPECT_LT(outputs, windows);
}

TEST_P(KwinEffectsWorkerTest, DisplaySetupFailureReappliesEffectsDuringCaptureFallback) {
  lease->stream_started(true);
  ASSERT_TRUE(wait_effects(1));
  {
    std::lock_guard lock(gate);
    fail_action = GetParam();
  }
  int output = 42;
  if (GetParam() == "prepare") {
    EXPECT_FALSE(lease->prepare(&output));
  } else {
    ASSERT_TRUE(lease->prepare(&output));
    EXPECT_FALSE(lease->begin(&output, "private-output"));
  }
  EXPECT_TRUE(wait_effects(2));
  EXPECT_EQ(connections, 2);
}

TEST_F(KwinEffectsWorkerTest, RepeatedEffectsFailuresKeepRetryCadence) {
  {
    std::lock_guard lock(gate);
    fail_action = "effects";
  }
  lease->stream_started(true);
  ASSERT_TRUE(wait_effects(2));
  const auto started = std::chrono::steady_clock::now();
  ASSERT_TRUE(wait_effects(3));
  EXPECT_GE(std::chrono::steady_clock::now() - started, std::chrono::milliseconds(200));
}

TEST_F(KwinEffectsWorkerTest, LostGuardianDefersFailedRecoveryWithoutRespawning) {
  auto output = std::make_shared<int>(42);
  ASSERT_TRUE(lease->prepare(output.get()));
  ASSERT_TRUE(lease->begin(output.get(), "private-output"));
  {
    std::lock_guard lock(gate);
    exit_action = "effects";
    fail_action = "restore-outputs";
  }
  lease->stream_started(true);
  ASSERT_TRUE(wait_effects(1));
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!kwin::exclusive_test_peer::deferred(*lease) && std::chrono::steady_clock::now() < end) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_TRUE(kwin::exclusive_test_peer::deferred(*lease));
  EXPECT_EQ(connections, 2);  // Exactly one emergency recovery guardian.
  std::this_thread::sleep_for(std::chrono::milliseconds(800));
  EXPECT_EQ(connections, 2);
  const auto started = std::chrono::steady_clock::now();
  lease->session_stopping(false);
  lease->finish(std::move(output), 0);
  lease->stream_stopped();
  lease.reset();
  EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::milliseconds(200));
  EXPECT_EQ(connections, 2);
}

TEST_F(KwinEffectsWorkerTest, ReconnectWaitsForOldRestoreBeforePreparingAndEntering) {
  auto old_output = std::make_shared<int>(1);
  auto new_output = std::make_shared<int>(2);
  ASSERT_TRUE(lease->prepare(old_output.get()));
  ASSERT_TRUE(lease->begin(old_output.get(), "old-output"));
  {
    std::lock_guard lock(gate);
    stall_restore = true;
  }
  auto restoring = std::async(std::launch::async, [&] {
    lease->finish(std::move(old_output), 0);
  });
  {
    std::unique_lock lock(gate);
    EXPECT_TRUE(received.wait_for(lock, std::chrono::seconds(3), [&] {
      return restore_requests == 1;
    }));
  }
  std::promise<void> requested;
  auto reconnecting = std::async(std::launch::async, [&] {
    requested.set_value();
    return lease->prepare(new_output.get()) && lease->begin(new_output.get(), "new-output");
  });
  requested.get_future().wait();
  EXPECT_EQ(reconnecting.wait_for(std::chrono::seconds(0)), std::future_status::timeout);
  release();
  restoring.get();
  EXPECT_TRUE(reconnecting.get());
  {
    std::lock_guard lock(gate);
    EXPECT_EQ(actions, (std::vector<std::string> {"prepare", "enter", "restore-outputs", "restore", "prepare", "enter"}));
  }
  lease->finish(std::move(new_output), 0);
}

TEST_F(KwinEffectsWorkerTest, NewCaptureCanRecoverAfterAnEarlierBoundedRestoreFailed) {
  auto output = std::make_shared<int>(42);
  ASSERT_TRUE(lease->prepare(output.get()));
  ASSERT_TRUE(lease->begin(output.get(), "private-output"));
  {
    std::lock_guard lock(gate);
    fail_action = "restore";
  }
  lease->finish(std::move(output), 0);
  ASSERT_TRUE(kwin::exclusive_test_peer::deferred(*lease));
  {
    std::lock_guard lock(gate);
    fail_action.clear();
  }
  auto next = std::make_shared<int>(43);
  ASSERT_TRUE(lease->prepare(next.get()));
  ASSERT_TRUE(lease->begin(next.get(), "next-output"));
  EXPECT_FALSE(kwin::exclusive_test_peer::deferred(*lease));
  lease->finish(std::move(next), 0);
  EXPECT_EQ(connections, 2);
}

TEST_F(KwinEffectsWorkerTest, NewCaptureRearmsEffectsConsumedWhileRecoveryWasDeferred) {
  auto output = std::make_shared<int>(42);
  ASSERT_TRUE(lease->prepare(output.get()));
  ASSERT_TRUE(lease->begin(output.get(), "private-output"));
  {
    std::lock_guard lock(gate);
    fail_action = "restore";
  }
  lease->finish(std::move(output), 0);
  ASSERT_TRUE(kwin::exclusive_test_peer::deferred(*lease));
  lease->stream_started(true);
  // Force the observed ordering: the new stream's dirty bit is consumed by
  // the worker while the earlier recovery latch still prevents applying it.
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (kwin::exclusive_test_peer::effects_pending(*lease) && std::chrono::steady_clock::now() < end) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_FALSE(kwin::exclusive_test_peer::effects_pending(*lease));
  {
    std::lock_guard lock(gate);
    EXPECT_EQ(effects_requests, 0);
    fail_action.clear();
  }
  auto next = std::make_shared<int>(43);
  ASSERT_TRUE(lease->prepare(next.get()));
  ASSERT_TRUE(lease->begin(next.get(), "next-output"));
  EXPECT_TRUE(wait_effects(1));
  lease->finish(std::move(next), 0);
}

TEST_F(KwinEffectsWorkerTest, HostShutdownDoesNotLaunchAnotherGuardian) {
  const auto shutdown = mail::man->event<bool>(mail::shutdown);
  shutdown->raise(true);
  auto reset = util::fail_guard([&] {
    shutdown->reset();
  });
  int output = 42;
  EXPECT_FALSE(lease->prepare(&output));
  EXPECT_EQ(connections, 0);
}

TEST_F(KwinEffectsWorkerTest, ClosingDesktopReplyStopsPolicyAndRecoveryRetries) {
  auto output = std::make_shared<int>(42);
  ASSERT_TRUE(lease->prepare(output.get()));
  ASSERT_TRUE(lease->begin(output.get(), "private-output"));
  {
    std::lock_guard lock(gate);
    session_closing = true;
    fail_action = "effects";
  }
  lease->stream_started(true);
  ASSERT_TRUE(wait_effects(1));
  std::this_thread::sleep_for(std::chrono::milliseconds(800));
  EXPECT_TRUE(kwin::exclusive_test_peer::deferred(*lease));
  EXPECT_EQ(connections, 1);
  lease->session_stopping(false);
  lease->finish(std::move(output), 0);
  lease->stream_stopped();
  int next = 43;
  EXPECT_FALSE(lease->prepare(&next));
  lease.reset();
  EXPECT_EQ(connections, 1);
  EXPECT_EQ(std::count(actions.begin(), actions.end(), "effects"), 1);
  EXPECT_EQ(std::count(actions.begin(), actions.end(), "restore-outputs"), 0);
}

INSTANTIATE_TEST_SUITE_P(DisplaySetup, KwinEffectsWorkerTest, ::testing::Values("prepare", "enter"));

TEST(KwinEffectsNestedTest, AllClientsShareRuntimeEffectsUntilLastDisconnect) {
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_EFFECTS") != "1" || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP() << "Requires the isolated nested-KWin effect harness";
  }
  const auto loaded = [] {
    namespace bp = boost::process::v1;
    bp::ipstream output;
    bp::child query(bp::search_path("qdbus6"), bp::args(std::vector<std::string> {"org.kde.KWin", "/Effects", "org.kde.kwin.Effects.isEffectLoaded", "blur"}), bp::std_out > output, bp::std_err > bp::null);
    std::string result;
    std::getline(output, result);
    query.wait();
    EXPECT_EQ(query.exit_code(), 0);
    return result == "true";
  };
  const auto wait_loaded = [&](bool expected) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (loaded() != expected && std::chrono::steady_clock::now() < end) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return loaded() == expected;
  };
  auto &lease = kwin::exclusive_t::instance();
  ASSERT_TRUE(loaded());
  lease.stream_started(false);
  std::this_thread::sleep_for(std::chrono::milliseconds(350));
  EXPECT_TRUE(loaded());
  lease.stream_stopped();
  lease.stream_started(true);
  EXPECT_TRUE(wait_loaded(false));
  lease.stream_started(true);  // Another client uses the same guardian policy.
  lease.stream_stopped();
  std::this_thread::sleep_for(std::chrono::milliseconds(350));
  EXPECT_FALSE(loaded());
  lease.stream_stopped();
  EXPECT_TRUE(wait_loaded(true));
}

TEST(KwinExclusiveNestedTest, ReconnectKeepsOutputAndFinalDisconnectExpires) {
  const auto name = lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_EXCLUSIVE_OUTPUT");
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (name.empty() || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP() << "Requires the isolated nested-KWin test harness";
  }
  auto output = std::make_shared<int>(42);
  std::weak_ptr<int> lifetime = output;
  auto &lease = kwin::exclusive_t::instance();
  ASSERT_TRUE(lease.prepare(output.get()));
  ASSERT_TRUE(lease.begin(output.get(), name));
  lease.finish(std::move(output), 5);
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  EXPECT_FALSE(lifetime.expired());
  auto resumed = lease.resume();
  ASSERT_TRUE(resumed);
  ASSERT_EQ(resumed.get(), lifetime.lock().get());
  ASSERT_TRUE(lease.begin(resumed.get(), name));
  lease.finish(std::move(resumed), 1);
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  EXPECT_FALSE(lifetime.expired());
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!lifetime.expired() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  EXPECT_TRUE(lifetime.expired());
}

TEST(KwinExclusiveNestedTest, RecoversSavedDeskWhenGuardianIsKilled) {
  const auto name = lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_EXCLUSIVE_OUTPUT");
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (name.empty() || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP() << "Requires the isolated nested-KWin test harness";
  }
  auto output = std::make_shared<int>(42);
  auto &lease = kwin::exclusive_t::instance();
  ASSERT_TRUE(lease.prepare(output.get()));
  ASSERT_TRUE(lease.begin(output.get(), name));
  const auto path = std::filesystem::path(lizardbyte::common::get_env("XDG_STATE_HOME")) / "porta/kwin-exclusive.json";
  std::ifstream snapshot(path);
  const auto state = nlohmann::json::parse(snapshot);
  ASSERT_EQ(kill(state.at("guardian_pid").get<int>(), SIGKILL), 0);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (std::filesystem::exists(path) && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  EXPECT_FALSE(std::filesystem::exists(path));
  lease.finish(std::move(output), 0);
}

TEST(KwinExclusiveNestedTest, NormalSessionEndBypassesReconnectGrace) {
  const auto name = lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_EXCLUSIVE_OUTPUT");
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (name.empty() || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP();
  }
  auto output = std::make_shared<int>(42);
  std::weak_ptr<int> lifetime = output;
  auto &lease = kwin::exclusive_t::instance();
  ASSERT_TRUE(lease.prepare(output.get()));
  ASSERT_TRUE(lease.begin(output.get(), name));
  lease.session_stopping(false);
  const auto started = std::chrono::steady_clock::now();
  lease.finish(std::move(output), 5);
  while (!lifetime.expired() && std::chrono::steady_clock::now() - started < std::chrono::seconds(3)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_TRUE(lifetime.expired());
  EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(3));
}

TEST(KwinExclusiveNestedTest, RotationSessionEndPreservesReconnectGrace) {
  const auto name = lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_EXCLUSIVE_OUTPUT");
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (name.empty() || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP();
  }
  auto output = std::make_shared<int>(42);
  std::weak_ptr<int> lifetime = output;
  auto &lease = kwin::exclusive_t::instance();
  ASSERT_TRUE(lease.prepare(output.get()));
  ASSERT_TRUE(lease.begin(output.get(), name));
  lease.session_stopping(true);
  lease.finish(std::move(output), 5);
  EXPECT_FALSE(lifetime.expired());
  auto resumed = lease.resume();
  ASSERT_TRUE(resumed);
  ASSERT_TRUE(lease.begin(resumed.get(), name));
  lease.session_stopping(false);
  lease.finish(std::move(resumed), 5);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!lifetime.expired() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_TRUE(lifetime.expired());
}

TEST(KwinExclusiveNestedTest, ActiveLeaseRestoresImmediatelyAtProcessExit) {
  const auto name = lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_EXCLUSIVE_OUTPUT");
  const auto runtime = lizardbyte::common::get_env("XDG_RUNTIME_DIR");
  if (name.empty() || runtime.find("/sunshine-exclusive-") == std::string::npos) {
    GTEST_SKIP() << "Requires the isolated nested-KWin test harness";
  }
  auto output = std::make_shared<int>(42);
  auto &lease = kwin::exclusive_t::instance();
  ASSERT_TRUE(lease.prepare(output.get()));
  ASSERT_TRUE(lease.begin(output.get(), name));
  // Deliberately leave the lease active. The harness verifies restore after exit,
  // while its independent Wayland owner keeps the virtual output connected.
}

TEST(KwinPortraitEncoderTest, EncodesNativePortraitFrameWithoutADisplay) {
  if (lizardbyte::common::get_env("SUNSHINE_TEST_NVENC_PORTRAIT") != "1") {
    GTEST_SKIP() << "Explicit opt-in required for NVIDIA hardware encoding";
  }
  const auto *codec = avcodec_find_encoder_by_name("hevc_nvenc");
  ASSERT_NE(codec, nullptr);
  auto *context = avcodec_alloc_context3(codec);
  auto *frame = av_frame_alloc();
  auto *packet = av_packet_alloc();
  const auto cleanup = util::fail_guard([&] {
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&context);
  });
  ASSERT_NE(context, nullptr);
  ASSERT_NE(frame, nullptr);
  ASSERT_NE(packet, nullptr);
  context->width = frame->width = 1440;
  context->height = frame->height = 3120;
  context->pix_fmt = AV_PIX_FMT_NV12;
  frame->format = AV_PIX_FMT_NV12;
  context->time_base = AVRational {1, 60};
  context->framerate = AVRational {60, 1};
  context->bit_rate = 20000000;
  ASSERT_GE(av_opt_set(context->priv_data, "preset", "p1", 0), 0);
  ASSERT_GE(av_opt_set(context->priv_data, "tune", "ull", 0), 0);
  ASSERT_GE(avcodec_open2(context, codec, nullptr), 0);
  ASSERT_GE(av_frame_get_buffer(frame, 32), 0);
  ptrdiff_t linesizes[4] {frame->linesize[0], frame->linesize[1], frame->linesize[2], frame->linesize[3]};
  ASSERT_GE(av_image_fill_black(frame->data, linesizes, AV_PIX_FMT_NV12, AVCOL_RANGE_MPEG, 1440, 3120), 0);
  ASSERT_GE(avcodec_send_frame(context, frame), 0);
  ASSERT_GE(avcodec_send_frame(context, nullptr), 0);
  ASSERT_GE(avcodec_receive_packet(context, packet), 0);
  EXPECT_GT(packet->size, 0);
  EXPECT_EQ(context->width, 1440);
  EXPECT_EQ(context->height, 3120);
}
#endif

TEST(KwinVirtualOutputTest, SupportsLaptopAndFractionalRefreshRates) {
  const auto mode = kwin::virtual_mode(true, true, 2880, 1800, 59.94, 200);
  ASSERT_TRUE(mode);
  EXPECT_EQ(mode->width, 2880);
  EXPECT_EQ(mode->height, 1800);
  EXPECT_EQ(mode->refresh_mhz, 59940);
  EXPECT_DOUBLE_EQ(mode->scale, 2.0);
}

TEST(KwinVirtualOutputTest, RejectsUnboundedDimensionsRefreshAndScale) {
  EXPECT_FALSE(kwin::virtual_mode(true, true, 0, 1440, 60, 100));
  EXPECT_FALSE(kwin::virtual_mode(true, true, 3120, 0, 60, 100));
  EXPECT_FALSE(kwin::virtual_mode(true, true, 16385, 1440, 60, 100));
  EXPECT_FALSE(kwin::virtual_mode(true, true, 3120, 16385, 60, 100));
  EXPECT_FALSE(kwin::virtual_mode(true, true, 3120, 1440, 0, 100));
  EXPECT_FALSE(kwin::virtual_mode(true, true, 3120, 1440, 1001, 100));
  EXPECT_FALSE(kwin::virtual_mode(true, true, 3120, 1440, std::numeric_limits<double>::quiet_NaN(), 100));
  EXPECT_FALSE(kwin::virtual_mode(true, true, 3120, 1440, 60, 99));
  EXPECT_FALSE(kwin::virtual_mode(true, true, 3120, 1440, 60, 401));
}

#if defined(SUNSHINE_BUILD_KWIN) && defined(SUNSHINE_BUILD_CUDA)
  // lib includes
  #include <lizardbyte/common/env.h>

  // local includes
  #include "src/config.h"
  #include "src/platform/linux/cuda.h"
  #include "src/video.h"

namespace platf {
  std::shared_ptr<display_t> kwin_display(mem_type_e type, const std::string &name, const video::config_t &config);
}

namespace {
  /**
   * @brief Explicitly requested physical mode and scale for a live compositor test.
   */
  struct virtual_live_case_t {
    int width;  ///< Physical pixel width.
    int height;  ///< Physical pixel height.
    int fps;  ///< Integer refresh rate.
    int fps_x100;  ///< Optional fractional rate in hundredths of a hertz.
    int scale;  ///< Logical scale percentage.
  };

  /**
   * @brief Opt-in tests that temporarily create an owned KWin output.
   */
  class KwinVirtualOutputLiveTest: public ::testing::TestWithParam<virtual_live_case_t> {};
}  // namespace

TEST_P(KwinVirtualOutputLiveTest, CapturesNativeClientFrameOverPipeWire) {
  if (lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_VIRTUAL") != "1") {
    GTEST_SKIP() << "Explicit opt-in required: creates a temporary virtual output in the live session";
  }
  const auto saved = config::video;
  const auto restore = util::fail_guard([&] {
    config::video = saved;
  });
  config::video.capture = "kwin";
  config::video.virtual_display = true;
  config::video.virtual_display_mode = "extend";  // Existing opt-in live tests never disable physical outputs.
  const auto &mode = GetParam();
  config::video.virtual_display_scale = mode.scale;
  const auto platform = platf::init();
  ASSERT_TRUE(platform);
  ASSERT_EQ(cuda::init(), 0);
  video::config_t client {};
  client.width = mode.width;
  client.height = mode.height;
  client.framerate = mode.fps;
  client.framerateX100 = mode.fps_x100;
  client.client_stream = true;
  auto display = platf::kwin_display(platf::mem_type_e::cuda, "", client);
  ASSERT_TRUE(display);
  EXPECT_EQ(display->width, mode.width);
  EXPECT_EQ(display->height, mode.height);
  EXPECT_EQ(display->logical_width, mode.width * 100 / mode.scale);
  EXPECT_EQ(display->logical_height, mode.height * 100 / mode.scale);
  bool cursor = true;
  bool got_frame = false;
  const auto status = display->capture(
    [&](std::shared_ptr<platf::img_t> &&image, bool captured) {
      got_frame = captured && image && image->width == mode.width && image->height == mode.height;
      return false;
    },
    [&](std::shared_ptr<platf::img_t> &image) {
      image = display->alloc_img();
      return image != nullptr;
    },
    &cursor
  );
  EXPECT_EQ(status, platf::capture_e::ok);
  EXPECT_TRUE(got_frame);
  display.reset();
}

TEST(KwinPortraitEncoderLiveTest, ConvertsNegotiatedCaptureAndEncodesAt120HzWithoutQueueing) {
  if (lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_VIRTUAL") != "1") {
    GTEST_SKIP() << "Explicit opt-in required: creates a temporary virtual output in the live session";
  }
  const auto saved = config::video;
  const auto restore = util::fail_guard([&] {
    config::video = saved;
  });
  config::video.capture = "kwin";
  config::video.virtual_display = true;
  // Explicit DPMS verification also exercises the production exclusive path.
  config::video.virtual_display_mode = lizardbyte::common::get_env("SUNSHINE_TEST_KWIN_DPMS") == "1" ? "exclusive" : "extend";
  const auto platform = platf::init();
  ASSERT_TRUE(platform);
  ASSERT_EQ(cuda::init(), 0);
  video::config_t client {};
  client.width = 1440;
  client.height = 3120;
  client.framerate = 120;
  client.client_stream = true;
  auto display = platf::kwin_display(platf::mem_type_e::cuda, "", client);
  ASSERT_TRUE(display);
  auto device = display->make_avcodec_encode_device(platf::pix_fmt_e::nv12);
  ASSERT_TRUE(device);
  AVBufferRef *hardware = nullptr;
  AVBufferRef *frames = nullptr;
  auto *context = avcodec_alloc_context3(avcodec_find_encoder_by_name("hevc_nvenc"));
  auto *packet = av_packet_alloc();
  const auto cleanup = util::fail_guard([&] {
    device.reset();
    av_packet_free(&packet);
    avcodec_free_context(&context);
    av_buffer_unref(&frames);
    av_buffer_unref(&hardware);
  });
  ASSERT_TRUE(context);
  ASSERT_TRUE(packet);
  ASSERT_GE(av_hwdevice_ctx_create(&hardware, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, 1), 0);
  frames = av_hwframe_ctx_alloc(hardware);
  ASSERT_TRUE(frames);
  auto *frame_context = reinterpret_cast<AVHWFramesContext *>(frames->data);
  frame_context->format = AV_PIX_FMT_CUDA;
  frame_context->sw_format = AV_PIX_FMT_NV12;
  frame_context->width = 1440;
  frame_context->height = 3120;
  device->init_hwframes(frame_context);
  ASSERT_GE(av_hwframe_ctx_init(frames), 0);
  context->width = 1440;
  context->height = 3120;
  context->pix_fmt = AV_PIX_FMT_CUDA;
  context->time_base = AVRational {1, 120};
  context->framerate = AVRational {120, 1};
  context->hw_frames_ctx = av_buffer_ref(frames);
  context->bit_rate = 47000000;
  context->max_b_frames = 0;
  ASSERT_GE(av_opt_set(context->priv_data, "preset", "p1", 0), 0);
  ASSERT_GE(av_opt_set(context->priv_data, "tune", "ull", 0), 0);
  ASSERT_GE(av_opt_set(context->priv_data, "delay", "0", 0), 0);
  ASSERT_GE(avcodec_open2(context, context->codec, nullptr), 0);
  auto *frame = av_frame_alloc();
  ASSERT_TRUE(frame);
  frame->width = 1440;
  frame->height = 3120;
  frame->format = AV_PIX_FMT_CUDA;
  ASSERT_EQ(device->set_frame(frame, frames), 0);  // Device takes ownership.
  bool cursor = true;
  bool encoded = false;
  EXPECT_EQ(display->capture([&](std::shared_ptr<platf::img_t> &&image, bool captured) {
    if (captured) {
      EXPECT_EQ(device->convert(*image), 0);
      EXPECT_GE(avcodec_send_frame(context, device->frame), 0);
      encoded = avcodec_receive_packet(context, packet) >= 0;
    }
    return false;
  },
                             [&](std::shared_ptr<platf::img_t> &image) {
                               image = display->alloc_img();
                               return image != nullptr;
                             },
                             &cursor),
            platf::capture_e::ok);
  EXPECT_TRUE(encoded);
  EXPECT_GT(packet->size, 0);
}

INSTANTIATE_TEST_SUITE_P(
  NativeClients,
  KwinVirtualOutputLiveTest,
  ::testing::Values(virtual_live_case_t {3120, 1440, 60, 0, 100}, virtual_live_case_t {1440, 3120, 60, 0, 100}, virtual_live_case_t {1440, 3120, 120, 0, 200}, virtual_live_case_t {2880, 1800, 90, 0, 150}, virtual_live_case_t {2400, 1600, 60, 5994, 200})
);
#endif

TEST(ClientDisplayScaleTest, ParsesOnlyBoundedIntegerPercentages) {
  for (const auto value : {"100", "125", "250", "400"}) {
    EXPECT_EQ(client_display::parse_scale(value), std::stoi(value));
  }
  for (const auto value : {"", "0", "99", "401", "-250", "+250", " 250", "250 ", "250x", "250.0", "999999999999999999999999"}) {
    EXPECT_EQ(client_display::parse_scale(value), 0) << value;
  }
}

TEST(ClientDisplayScaleTest, FallsBackWithoutLeakingBetweenClients) {
  EXPECT_EQ(client_display::select_scale(250, 100), 250);
  EXPECT_EQ(client_display::select_scale(0, 150), 150);
  EXPECT_EQ(client_display::select_scale(99, 150), 150);
  EXPECT_EQ(client_display::select_scale(401, 150), 150);
  const auto portrait = kwin::virtual_mode(true, true, 1440, 3120, 60, client_display::select_scale(275, 100));
  const auto landscape = kwin::virtual_mode(true, true, 3120, 1440, 60, client_display::select_scale(150, 100));
  ASSERT_TRUE(portrait);
  ASSERT_TRUE(landscape);
  EXPECT_DOUBLE_EQ(portrait->scale, 2.75);
  EXPECT_DOUBLE_EQ(landscape->scale, 1.5);
  EXPECT_DOUBLE_EQ(kwin::virtual_mode(true, true, 1920, 1080, 60, client_display::select_scale(0, 100))->scale, 1.0);
}
