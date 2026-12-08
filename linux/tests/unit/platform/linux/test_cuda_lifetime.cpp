/**
 * @file tests/unit/platform/linux/test_cuda_lifetime.cpp
 * @brief GPU lifetime regressions; skip when no CUDA device is available.
 */
#if defined(__linux__) && defined(SUNSHINE_BUILD_CUDA)
  // standard includes
  #include <barrier>
  #include <thread>

  // lib includes
  #include <ffnvcodec/dynlink_loader.h>

  // test includes
  #include "../../../tests_common.h"

  // local includes
  #include "src/platform/linux/cuda.h"
  #include "src/platform/linux/graphics.h"
  #include "src/video.h"

namespace {
  /** @brief Exercise the real driver without creating a display or capture session. */
  class CudaLifetimeTest: public testing::Test {
  protected:
    void SetUp() override {
      if (cuda_load_functions(&functions, nullptr) || functions->cuInit(0) != CUDA_SUCCESS) {
        GTEST_SKIP() << "No CUDA driver/device";
      }
      ASSERT_EQ(cuda::init(), 0);
      ASSERT_EQ(active(), 0);
    }

    void TearDown() override {
      cuda_free_functions(&functions);
    }

    /** @brief Query whether this process still owns an active primary context. */
    int active() {
      unsigned int flags = 0;
      int result = -1;
      EXPECT_EQ(functions->cuDevicePrimaryCtxGetState(0, &flags, &result), CUDA_SUCCESS);
      return result;
    }

    CudaFunctions *functions = nullptr;  ///< Independently loaded driver entry points.
  };
}  // namespace

TEST_F(CudaLifetimeTest, LastResourceReleasesRuntimeAndCanReconnect) {
  for (int cycle = 0; cycle < 3; ++cycle) {
    auto owner = std::make_unique<cuda::context_ref_t>();
    auto stream = cuda::make_stream();
    ASSERT_TRUE(stream);
    stream.reset();
    EXPECT_EQ(active(), 1);
    owner.reset();
    EXPECT_EQ(active(), 0);
  }
}

TEST_F(CudaLifetimeTest, DetachedTeardownDoesNotResetAReconnectedSession) {
  auto old_session = std::make_unique<cuda::context_ref_t>();
  auto stream = cuda::make_stream();
  ASSERT_TRUE(stream);
  auto reconnect = std::make_unique<cuda::context_ref_t>();
  std::jthread teardown([owner = std::move(old_session), stream = std::move(stream)]() mutable {
    stream.reset();
    owner.reset();
  });
  teardown.join();
  EXPECT_EQ(active(), 1);
  auto reconnected_stream = cuda::make_stream();
  ASSERT_TRUE(reconnected_stream);
  reconnected_stream.reset();
  reconnect.reset();
  EXPECT_EQ(active(), 0);
}

TEST_F(CudaLifetimeTest, FfmpegBufferReferenceOutlivesEncodeDevice) {
  const auto *formats = dynamic_cast<const video::encoder_platform_formats_avcodec *>(video::nvenc.platform_formats.get());
  ASSERT_NE(formats, nullptr);
  auto device = cuda::make_avcodec_encode_device(64, 64, false);
  ASSERT_TRUE(device);
  auto result = formats->init_avcodec_hardware_input_buffer(device.get());
  ASSERT_TRUE(result.has_left());
  video::avcodec_buffer_t context = std::move(result.left());
  video::avcodec_buffer_t retained {av_buffer_ref(context.get())};
  ASSERT_TRUE(retained);
  auto stream = cuda::make_stream();
  ASSERT_TRUE(stream);
  stream.reset();
  context.reset();
  device.reset();
  EXPECT_EQ(active(), 1);
  retained.reset();
  EXPECT_EQ(active(), 0);
}

TEST_F(CudaLifetimeTest, ReconnectRacesTheLastTeardown) {
  for (int cycle = 0; cycle < 20; ++cycle) {
    auto old_session = std::make_unique<cuda::context_ref_t>();
    auto old_stream = cuda::make_stream();
    ASSERT_TRUE(old_stream);
    std::barrier gate(2);
    std::jthread teardown([&gate, owner = std::move(old_session), stream = std::move(old_stream)]() mutable {
      gate.arrive_and_wait();
      stream.reset();
      owner.reset();
    });
    gate.arrive_and_wait();
    auto reconnect = std::make_unique<cuda::context_ref_t>();
    auto stream = cuda::make_stream();
    ASSERT_TRUE(stream);
    teardown.join();
    EXPECT_EQ(functions->cuStreamSynchronize(stream.get()), CUDA_SUCCESS);
    stream.reset();
    reconnect.reset();
    EXPECT_EQ(active(), 0);
  }
}

TEST_F(CudaLifetimeTest, ReleasesOnlyInitializedEglThreadStateWithoutACurrentContext) {
  auto get_current = eglGetCurrentContext;
  auto release = eglReleaseThread;
  auto restore = util::fail_guard([&] {
    eglGetCurrentContext = get_current;
    eglReleaseThread = release;
  });
  static int releases;
  releases = 0;
  eglReleaseThread = []() -> EGLBoolean {
    ++releases;
    return EGL_TRUE;
  };
  eglGetCurrentContext = []() -> EGLContext {
    return EGL_NO_CONTEXT;
  };
  {
    cuda::context_ref_t owner;
  }
  EXPECT_EQ(releases, 1);
  eglGetCurrentContext = []() -> EGLContext {
    return reinterpret_cast<EGLContext>(1);
  };
  {
    cuda::context_ref_t owner;
  }
  EXPECT_EQ(releases, 1);
  eglGetCurrentContext = nullptr;
  {
    cuda::context_ref_t owner;
  }
  EXPECT_EQ(releases, 1);
}

TEST_F(CudaLifetimeTest, ProbeCleanupKeepsTheAcceptedLaunchContextWarm) {
  auto get_current = eglGetCurrentContext;
  auto release = eglReleaseThread;
  auto restore = util::fail_guard([&] {
    eglGetCurrentContext = get_current;
    eglReleaseThread = release;
  });
  static int releases;
  releases = 0;
  eglGetCurrentContext = []() -> EGLContext {
    return EGL_NO_CONTEXT;
  };
  eglReleaseThread = []() -> EGLBoolean {
    ++releases;
    return EGL_TRUE;
  };
  auto launch = std::make_unique<cuda::context_ref_t>();
  {
    cuda::context_ref_t probe;
    auto stream = cuda::make_stream();
    ASSERT_TRUE(stream);
  }
  EXPECT_EQ(releases, 1);
  EXPECT_EQ(active(), 1);
  launch.reset();
  EXPECT_EQ(releases, 2);
  EXPECT_EQ(active(), 0);
}
#endif
