/**
 * @file tests/integration/linux/pipewire_frame_lifetime.cc
 * @brief Exercise real capture callbacks with a producer that reuses returned buffers.
 *
 * This standalone test needs no compositor, PipeWire daemon, GPU, or network.
 * Compile against the host's dependencies with SUNSHINE_TESTS defined.
 */
#include "src/platform/linux/pipewire.cpp"

#include <deque>
#include <iostream>
#include <stdexcept>
#include <sys/mman.h>

boost::log::sources::severity_logger<int> debug;  ///< Standalone callback logging.
boost::log::sources::severity_logger<int> warning;  ///< Standalone graphics logging.
boost::log::sources::severity_logger<int> error;  ///< Standalone graphics logging.

namespace gl {
  GladGLContext ctx;  ///< Fake GL function table used only by the standalone test.
}

namespace {
  constexpr int width = 64;
  constexpr int height = 32;
  constexpr int row_bytes = width * 4;
  constexpr int frame_bytes = row_bytes * height;
  std::deque<pw_buffer *> pending;
  std::vector<pw_buffer *> returned;
  std::mutex returned_mutex;
  std::condition_variable returned_changed;

  /** @brief Deterministic fake EGL completion, without any GPU or GL context. */
  struct completion_t {
    std::mutex mutex;
    std::condition_variable changed;
    bool entered = false;
    bool complete = false;
    bool fail_create = false;
    bool fail_wait = false;
    int finished = 0;
    int destroyed = 0;
  } completion;

  /** @brief Insert a fake fence after the submitted source reads. */
  EGLSync EGLAPIENTRY create_sync(EGLDisplay, EGLenum, const EGLAttrib *) {
    return completion.fail_create ? EGL_NO_SYNC : reinterpret_cast<EGLSync>(&completion);
  }

  /** @brief Block the completion worker until the test finishes the GPU read. */
  EGLint EGLAPIENTRY wait_sync(EGLDisplay, EGLSync, EGLint, EGLTime) {
    std::unique_lock lock(completion.mutex);
    completion.entered = true;
    completion.changed.notify_all();
    completion.changed.wait(lock, [] {
      return completion.complete || completion.fail_wait;
    });
    return completion.fail_wait ? EGL_FALSE : EGL_CONDITION_SATISFIED;
  }

  /** @brief Count destruction after the worker has stopped using a fence. */
  EGLBoolean EGLAPIENTRY destroy_sync(EGLDisplay, EGLSync) {
    ++completion.destroyed;
    return EGL_TRUE;
  }

  /** @brief Model the synchronous fallback and teardown drain. */
  void GLAD_API_PTR finish() {
    std::lock_guard lock(completion.mutex);
    ++completion.finished;
    completion.complete = true;
    completion.changed.notify_all();
  }

  /** @brief Fake submission never completes the GPU read by itself. */
  void GLAD_API_PTR flush() {}

  /** @brief Fail even when the host build defines NDEBUG. */
  void require(bool condition, const char *message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  /** @brief Simulated exported storage; ordinary memfds let us observe aliasing. */
  struct producer_buffer_t {
    int fd = memfd_create("porta-frame-ownership-test", MFD_CLOEXEC);
    spa_chunk chunk {.offset = 0, .size = frame_bytes, .stride = row_bytes};
    spa_data plane {};
    spa_buffer buffer {};
    pw_buffer pw {};

    producer_buffer_t() {
      require(fd >= 0 && ftruncate(fd, frame_bytes) == 0, "Cannot allocate simulated frame");
      std::vector<unsigned char> pixels(frame_bytes, 32);
      require(pwrite(fd, pixels.data(), pixels.size(), 0) == frame_bytes, "Cannot initialize frame");
      plane.type = SPA_DATA_DmaBuf;
      plane.fd = fd;
      plane.maxsize = frame_bytes;
      plane.chunk = &chunk;
      buffer.n_datas = 1;
      buffer.datas = &plane;
      pw.buffer = &buffer;
    }

    ~producer_buffer_t() {
      close(fd);
    }
  };
}  // namespace

/** @brief Inject just one newly delivered frame into the production callback. */
extern "C" pw_buffer *pw_stream_dequeue_buffer(pw_stream *) {
  if (pending.empty()) {
    return nullptr;
  }
  auto *buffer = pending.front();
  pending.pop_front();
  return buffer;
}

/** @brief A producer may repaint a buffer immediately after it is returned. */
extern "C" int pw_stream_queue_buffer(pw_stream *, pw_buffer *buffer) {
  std::lock_guard lock(returned_mutex);
  returned.push_back(buffer);
  std::vector<unsigned char> line(row_bytes, 224);
  require(pwrite(buffer->buffer->datas[0].fd, line.data(), line.size(), row_bytes * 8) == row_bytes, "Cannot repaint returned frame");
  returned_changed.notify_all();
  return 0;
}

namespace pipewire {
  /** @brief Test access to the actual callback and image handoff implementation. */
  struct frame_lifetime_test_t {
    /** @brief Configure an unconnected callback fixture without any external services. */
    static void prepare(pipewire_t &capture, producer_buffer_t &buffer) {
      auto &state = capture.stream_data;
      state.returns->stream = reinterpret_cast<pw_stream *>(&state);
      state.format.info.raw.size = {width, height};
      state.drm_format = DRM_FORMAT_XRGB8888;
      pipewire_t::on_add_buffer(&state, &buffer.pw);
    }

    /** @brief Deliver a frame through the actual producer callback. */
    static void deliver(pipewire_t &capture, producer_buffer_t &buffer) {
      pending.push_back(&buffer.pw);
      pipewire_t::on_process(&capture.stream_data);
    }

    /** @brief Hand off an image exactly as snapshot does, including idle pool ownership. */
    static std::shared_ptr<platf::img_t> consume(pipewire_t &capture) {
      auto storage = std::make_shared<img_descriptor_t>();
      std::fill_n(storage->sd.fds, 4, -1);
      std::shared_ptr<platf::img_t> image = storage;
      capture.fill_img(image.get());
      pipewire_t::retain_img(image);
      return image;
    }

    /** @brief A captured scanline must stay unchanged until the last encoder releases it. */
    static void retained_frame() {
      producer_buffer_t first, second;
      pipewire_t capture;
      prepare(capture, first);
      auto &state = capture.stream_data;
      pipewire_t::on_add_buffer(&state, &second.pw);

      auto storage = std::make_shared<img_descriptor_t>();
      std::fill_n(storage->sd.fds, 4, -1);
      std::shared_ptr<platf::img_t> image = storage;
      pending.push_back(&first.pw);
      pipewire_t::on_process(&state);
      capture.fill_img(image.get());
      pipewire_t::retain_img(image);
      require(storage->sd.fds[0] >= 0, "Production fill_img did not export a frame");

      pending.push_back(&second.pw);
      pipewire_t::on_process(&state);

      std::vector<unsigned char> pixels(frame_bytes);
      require(pread(storage->sd.fds[0], pixels.data(), pixels.size(), 0) == frame_bytes, "Cannot read captured frame");
      int changed = std::count_if(pixels.begin(), pixels.end(), [](auto value) {
        return value != 32;
      });
      std::cout << "retained_frame_changed_bytes=" << changed
                << " returned_buffers=" << returned.size() << '\n';
      require(changed == 0, "Captured DMA-BUF was repainted while the encoder still held its image");
      auto other_encoder = image;
      image.reset();
      require(returned.empty(), "Returned a buffer while another encoder still held it");
      other_encoder.reset();
      require(returned.size() == 1 && returned.front() == &first.pw, "Idle capture-pool image prevented producer buffer reuse");
      require(storage.use_count() == 1, "Consumer wrapper retained the idle image");
      std::cout << "multiple_consumers_and_idle_pool_release=passed\n";
    }

    /** @brief Removal invalidates old leases even if PipeWire reuses the same address. */
    static void removed_buffer() {
      returned.clear();
      producer_buffer_t source;
      pipewire_t capture;
      prepare(capture, source);
      deliver(capture, source);
      auto old_image = consume(capture);
      pipewire_t::on_remove_buffer(&capture.stream_data, &source.pw);
      pipewire_t::on_add_buffer(&capture.stream_data, &source.pw);
      old_image.reset();
      require(returned.empty(), "Returned an allocation after its remove_buffer callback");
      deliver(capture, source);
      auto new_image = consume(capture);
      new_image.reset();
      require(returned.size() == 1, "Failed to return the new allocation at the reused address");
      // Also cover removal before capture has consumed the pending frame.
      deliver(capture, source);
      pipewire_t::on_remove_buffer(&capture.stream_data, &source.pw);
      require(!capture.stream_data.current_buffer && !capture.stream_data.current_dmabuf, "Retained a pointer to a removed pending buffer");
      require(returned.size() == 1, "Returned a removed pending buffer");
      std::cout << "allocation_removal_and_pointer_reuse=passed\n";
    }

    /** @brief A late consumer must safely release after the capture object disconnects. */
    static void capture_teardown() {
      returned.clear();
      producer_buffer_t source;
      std::shared_ptr<platf::img_t> image;
      std::weak_ptr<buffer_return_state_t> loop_lifetime;
      {
        pipewire_t capture;
        prepare(capture, source);
        loop_lifetime = capture.returns;
        deliver(capture, source);
        image = consume(capture);
      }
      require(!loop_lifetime.expired(), "Destroyed the callback loop before the final frame release");
      std::thread encoder([retained = std::move(image)]() mutable {
        retained.reset();
      });
      encoder.join();
      require(loop_lifetime.expired(), "Leaked the callback loop after the final frame release");
      require(returned.empty(), "Returned a frame to a disconnected stream");
      std::cout << "late_release_after_capture_teardown=passed\n";
    }

    /** @brief Frames superseded before consumption must return without leaking. */
    static void dropped_frames() {
      returned.clear();
      producer_buffer_t first, second;
      pipewire_t capture;
      prepare(capture, first);
      pipewire_t::on_add_buffer(&capture.stream_data, &second.pw);
      pending.push_back(&first.pw);
      pending.push_back(&second.pw);
      pipewire_t::on_process(&capture.stream_data);
      require(returned.size() == 1 && returned[0] == &first.pw, "Queue draining failed to return a superseded frame");
      deliver(capture, first);
      require(returned.size() == 2 && returned[1] == &second.pw, "Replacing an unconsumed frame leaked its buffer lease");
      std::cout << "superseded_frame_release=passed\n";
    }

    /** @brief CPU conversion return must not return a buffer before GPU completion. */
    static void gpu_completion(bool fail_create = false, bool fail_wait = false) {
      returned.clear();
      completion.entered = completion.complete = false;
      completion.fail_create = fail_create;
      completion.fail_wait = fail_wait;
      completion.finished = completion.destroyed = 0;
      eglCreateSync = create_sync;
      eglClientWaitSync = wait_sync;
      eglDestroySync = destroy_sync;
      gl::ctx.Finish = finish;
      gl::ctx.Flush = flush;

      producer_buffer_t source;
      pipewire_t capture;
      prepare(capture, source);
      deliver(capture, source);
      auto image = consume(capture);
      auto &descriptor = static_cast<egl::img_descriptor_t &>(*image);
      {
        egl::source_read_queue_t reads;
        reads.retain(EGL_NO_DISPLAY, descriptor.consumer.lock());
        image.reset();  // video.cpp drops its image immediately after convert().
        if (!fail_create) {
          require(returned.empty(), "Producer buffer returned before the GPU read completed");
          std::unique_lock lock(completion.mutex);
          require(completion.changed.wait_for(lock, std::chrono::seconds(2), [] {
            return completion.entered;
          }),
                  "GPU completion worker did not start");
          require(returned.empty(), "Producer buffer returned before the GPU read completed");
          require(completion.finished == 0, "Conversion blocked the encoder on glFinish");
          if (!fail_wait) {
            completion.complete = true;
            completion.changed.notify_all();
            lock.unlock();
            std::unique_lock returned_lock(returned_mutex);
            require(returned_changed.wait_for(returned_lock, std::chrono::seconds(2), [] {
              return !returned.empty();
            }),
                    "GPU completion did not release the producer buffer asynchronously");
          }
        } else {
          require(completion.finished == 1, "Fence failure released the source without waiting");
        }
      }
      require(returned.size() == 1 && returned[0] == &source.pw, "GPU completion failed to return exactly one producer buffer");
      require(completion.destroyed == (fail_create ? 0 : 1), "GPU completion leaked its fence");
      std::cout << "gpu_completion_release fail_create=" << fail_create << " fail_wait=" << fail_wait << " passed\n";
    }
  };
}  // namespace pipewire

int main(int, char **) {
  pw_init(nullptr, nullptr);
  try {
    pipewire::frame_lifetime_test_t::retained_frame();
    pipewire::frame_lifetime_test_t::removed_buffer();
    pipewire::frame_lifetime_test_t::capture_teardown();
    pipewire::frame_lifetime_test_t::dropped_frames();
    pipewire::frame_lifetime_test_t::gpu_completion();
    pipewire::frame_lifetime_test_t::gpu_completion(true);
    pipewire::frame_lifetime_test_t::gpu_completion(false, true);
    pw_deinit();
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
