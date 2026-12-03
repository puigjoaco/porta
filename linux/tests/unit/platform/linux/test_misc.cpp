/**
 * @file tests/unit/platform/linux/test_misc.cpp
 * @brief Tests for Linux platform utility functions.
 */

#ifdef __linux__

  // standard includes
  #include <array>
  #include <cstdlib>
  #include <optional>
  #include <string>
  #include <sys/resource.h>
  #include <thread>

  // lib includes
  #include <gtest/gtest.h>

  // local includes
  #include "src/config.h"
  #include "src/logging.h"
  #include "src/platform/linux/graphics.h"
  #include "src/platform/linux/misc.h"
  #include "src/video.h"

namespace {
  /**
   * @brief Restore one environment variable when a test scope ends.
   */
  class environment_guard_t {
  public:
    /**
     * @brief Save the current value of an environment variable.
     *
     * @param name Environment variable name to restore.
     */
    explicit environment_guard_t(const char *name):
        name_ {name} {
      if (const char *value = std::getenv(name)) {
        value_ = value;
      }
    }

    /**
     * @brief Restore the saved value or remove the variable when it was originally absent.
     */
    ~environment_guard_t() {
      if (value_) {
        setenv(name_.c_str(), value_->c_str(), 1);
      } else {
        unsetenv(name_.c_str());
      }
    }

  private:
    std::string name_;  ///< Environment variable name.
    std::optional<std::string> value_;  ///< Value present before the test changed the environment.
  };

  constexpr std::array unsafe_environment_variables {
    "GDK_PIXBUF_MODULEDIR",
    "GDK_PIXBUF_MODULE_FILE",
    "GIO_EXTRA_MODULES",
    "GTK3_MODULES",
    "GTK_EXE_PREFIX",
    "GTK_IM_MODULE_FILE",
    "GTK_MODULES",
    "GTK_PATH",
    "QML2_IMPORT_PATH",
    "QML_IMPORT_PATH",
    "QT_PLUGIN_PATH",
    "QT_QPA_PLATFORM_PLUGIN_PATH",
  };

  /**
   * @brief Synchronize asynchronous test logging before changing the process environment.
   *
   * GoogleTest emits test-start records before fixture setup. Draining those records prevents the logging formatter
   * from reading environment-dependent state concurrently with `setenv()` or `unsetenv()` on older glibc releases.
   */
  class ProcessEnvironmentSecurity: public testing::Test {
  protected:
    /**
     * @brief Wait for pending test-start log records to finish formatting.
     */
    void SetUp() override {
      logging::log_flush();
    }
  };
}  // namespace

TEST(ThreadPriority, AdjustsOnlyTheCallingThreadWithoutCapabilities) {
  const int caller_nice = getpriority(PRIO_PROCESS, 0);
  int worker_nice = 0;
  std::thread worker {[&] {
    platf::adjust_thread_priority(platf::thread_priority_e::low);
    worker_nice = getpriority(PRIO_PROCESS, 0);
  }};
  worker.join();
  EXPECT_EQ(worker_nice, 10);
  EXPECT_EQ(getpriority(PRIO_PROCESS, 0), caller_nice);
}

TEST_F(ProcessEnvironmentSecurity, RemovesModuleLoaders) {
  std::array<std::optional<environment_guard_t>, unsafe_environment_variables.size()> guards;
  for (std::size_t index = 0; index < unsafe_environment_variables.size(); ++index) {
    const auto *variable = unsafe_environment_variables[index];
    guards[index].emplace(variable);
    ASSERT_EQ(setenv(variable, "/tmp/untrusted-module", 1), 0);
  }

  ASSERT_TRUE(platf::sanitize_process_environment());
  for (const auto *variable : unsafe_environment_variables) {
    EXPECT_EQ(std::getenv(variable), nullptr) << variable;
  }
}

TEST_F(ProcessEnvironmentSecurity, PreservesTraySessionVariables) {
  environment_guard_t platform_theme_guard {"QT_QPA_PLATFORMTHEME"};
  environment_guard_t wayland_display_guard {"WAYLAND_DISPLAY"};
  ASSERT_EQ(setenv("QT_QPA_PLATFORMTHEME", "gtk3", 1), 0);
  ASSERT_EQ(setenv("WAYLAND_DISPLAY", "wayland-test", 1), 0);

  ASSERT_TRUE(platf::sanitize_process_environment());
  EXPECT_STREQ(std::getenv("QT_QPA_PLATFORMTHEME"), "gtk3");
  EXPECT_STREQ(std::getenv("WAYLAND_DISPLAY"), "wayland-test");
}

  #ifdef SUNSHINE_BUILD_DRM
    #if defined(SUNSHINE_BUILD_CUDA) || defined(SUNSHINE_BUILD_VAAPI)
namespace platf::testing {
  /** @brief Construct the production sleeping probe with an isolated descriptor. */
  std::shared_ptr<display_t> make_kms_sleeping_probe(mem_type_e mem_type, int width, int height, file_t render_fd);
}  // namespace platf::testing

TEST(PortaKmsSleepingProbe, HardwareProbesUseBlankFramesAndRetainTheirGpuDescriptor) {
  for (const auto type : {platf::mem_type_e::vaapi, platf::mem_type_e::cuda}) {
    const int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    auto display = platf::testing::make_kms_sleeping_probe(type, 1920, 1080, fd);
    ASSERT_TRUE(display);
    EXPECT_EQ(display->width, 1920);
    EXPECT_EQ(display->height, 1080);
    EXPECT_EQ(display->env_width, 1920);
    EXPECT_EQ(display->env_height, 1080);
    auto img = display->alloc_img();
    ASSERT_TRUE(img);
    EXPECT_EQ(img->width, 1920);
    EXPECT_EQ(img->height, 1080);
    EXPECT_EQ(img->pixel_pitch, 4);
    auto descriptor = dynamic_cast<egl::img_descriptor_t *>(img.get());
    ASSERT_NE(descriptor, nullptr);
    EXPECT_EQ(descriptor->sequence, 0);
    for (const auto dma_fd : descriptor->sd.fds) {
      EXPECT_EQ(dma_fd, -1);
    }
    EXPECT_EQ(display->dummy_img(img.get()), 0);
    bool cursor = false;
    EXPECT_EQ(display->capture({}, {}, &cursor), platf::capture_e::error);
    EXPECT_NE(fcntl(fd, F_GETFD), -1);
    display.reset();
    EXPECT_EQ(fcntl(fd, F_GETFD), -1);
    EXPECT_EQ(errno, EBADF);
  }
}
    #endif

TEST(KmsCapturePolicy, ExplicitKmsRemainsRequiredWithoutDiscoveredDisplays) {
  // Discovery may fail at the greeter or during an exclusive-output restore.
  // Both privilege retention and fatal startup handling must follow configuration.
  EXPECT_TRUE(platf::kms::capture_is_required("kms"));
}

TEST(KmsCapturePolicy, OtherBackendsPreserveOptionalStartupBehavior) {
  for (const auto *capture : {"", "nvfbc", "wlr", "x11", "portal", "kwin"}) {
    EXPECT_FALSE(platf::kms::capture_is_required(capture)) << capture;
  }
}

TEST(KmsCapturePolicy, SleepingConnectedOutputCanProbeWithoutScanout) {
  EXPECT_TRUE(platf::kms::can_probe_sleeping_output(true, true, 2560, 1440, false));
}

TEST(KmsCapturePolicy, SleepingOutputNeverSuppliesFakeClientCapture) {
  EXPECT_FALSE(platf::kms::can_probe_sleeping_output(true, true, 2560, 1440, true));
}

TEST(KmsCapturePolicy, MissingOrAwakeOutputsDoNotBypassCaptureValidation) {
  EXPECT_FALSE(platf::kms::can_probe_sleeping_output(false, true, 2560, 1440, false));
  EXPECT_FALSE(platf::kms::can_probe_sleeping_output(true, false, 2560, 1440, false));
  EXPECT_FALSE(platf::kms::can_probe_sleeping_output(true, true, 0, 1440, false));
  EXPECT_FALSE(platf::kms::can_probe_sleeping_output(true, true, 2560, 0, false));
  EXPECT_FALSE(platf::kms::can_probe_sleeping_output(true, true, -1, 1440, false));
  EXPECT_FALSE(platf::kms::can_probe_sleeping_output(true, true, 2560, -1, false));
}

    #ifdef SUNSHINE_BUILD_CUDA
TEST(KmsSleepingOutputLiveTest, ValidatesRealNvencWithoutScanout) {
  const auto *output = std::getenv("SUNSHINE_TEST_KMS_SLEEPING_OUTPUT");
  if (!output || !*output) {
    GTEST_SKIP() << "Requires an explicitly selected sleeping DRM output and CAP_SYS_ADMIN";
  }
  ASSERT_TRUE(platf::sanitize_process_environment());
  platf::kms::ensure_privileged_drm_worker_started();
  platf::drop_elevated_privileges(true);
  const auto saved = config::video;
  const auto restore = util::fail_guard([&] {
    config::video = saved;
  });
  config::video.capture = "kms";
  config::video.output_name = output;
  config::video.encoder = "nvenc";
  config::video.hevc_mode = 0;
  config::video.av1_mode = 0;
  const auto platform = platf::init();
  ASSERT_TRUE(platform);
  const auto names = platf::display_names(platf::mem_type_e::cuda);
  ASSERT_NE(std::ranges::find(names, output), names.end());
  ASSERT_EQ(video::probe_encoders(), 0);

  // With no session input allocated, the sleeping connector must never yield
  // a fake display to a streaming request even after a successful encode probe.
  video::config_t client {};
  client.width = 1920;
  client.height = 1080;
  client.framerate = 60;
  client.client_stream = true;
  EXPECT_FALSE(platf::display(platf::mem_type_e::cuda, output, client));

  if (const auto *wake = std::getenv("SUNSHINE_TEST_KMS_WAKE"); wake && std::string_view(wake) == "1") {
    // Exercise the same uinput mouse motion used before greeter capture, without
    // relying on a user-session KWin fake-input connection or a physical mouse.
    auto input = platf::input();
    ASSERT_TRUE(input);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    platf::move_mouse(input, 1, 1);
    platf::move_mouse(input, -1, -1);
    const auto display = platf::display(platf::mem_type_e::cuda, output, client);
    ASSERT_TRUE(display);
    bool cursor = false;
    bool captured = false;
    EXPECT_EQ(display->capture([&](std::shared_ptr<platf::img_t> &&image, bool valid) {
      captured = valid && image && image->width > 0 && image->height > 0;
      return false;
    },
                               [&](std::shared_ptr<platf::img_t> &image) {
                                 image = display->alloc_img();
                                 return image != nullptr;
                               },
                               &cursor),
              platf::capture_e::ok);
    EXPECT_TRUE(captured);
  }
}
    #endif
  #endif

#endif  // __linux__

#if defined(__linux__) && defined(SUNSHINE_BUILD_DRM)
TEST(KmsSelectionTest, MissingConfiguredConnectorFallsBackToAvailableSleepingOutput) {
  // Real failure: DP-3 drops hotplug on sleep; HDMI-A-5 stays connected but DPMS-off.
  const std::vector<std::string> sleeping {"HDMI-A-5"};
  EXPECT_EQ(platf::kms::resolve_output_name("DP-3", sleeping), "HDMI-A-5");
  EXPECT_EQ(platf::kms::resolve_output_name("1", sleeping), "HDMI-A-5");
  EXPECT_EQ(platf::kms::resolve_output_name("DP-3", {}), "DP-3");
  EXPECT_EQ(platf::kms::resolve_output_name("1", {}), "1");
  EXPECT_EQ(platf::kms::resolve_output_name("", {}), "");
}

TEST(KmsSelectionTest, WakeOnlyWhenSelectedScanoutIsUnavailable) {
  const std::vector<std::string> outputs {"HDMI-A-5", "DP-3"};
  EXPECT_FALSE(platf::kms::output_needs_wake("DP-3", outputs, false));
  EXPECT_TRUE(platf::kms::output_needs_wake("DP-3", outputs, true));
  EXPECT_TRUE(platf::kms::output_needs_wake("DP-9", outputs, false));
  EXPECT_TRUE(platf::kms::output_needs_wake("DP-3", {}, false));
  EXPECT_TRUE(platf::kms::output_needs_wake("", {}, false));
}

TEST(KmsSelectionTest, SleepingConnectorKeepsItsIdentityWhenWakeChangesIndices) {
  const std::vector<std::string> initial {"DP-1", "HDMI-A-1"};
  const auto selected = platf::kms::resolve_output_name("0", initial);
  EXPECT_EQ(selected, "DP-1");
  const std::vector<std::string> awake {"HDMI-A-1", "DP-1"};
  EXPECT_EQ(platf::kms::resolve_output_name(selected, awake), "DP-1");
  EXPECT_EQ(platf::kms::resolve_output_name("0", awake), "HDMI-A-1");
  EXPECT_EQ(platf::kms::resolve_output_name("", initial), "DP-1");
  EXPECT_EQ(platf::kms::resolve_output_name("9", initial), "DP-1");
}
#endif
