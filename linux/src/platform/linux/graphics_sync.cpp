/**
 * @file src/platform/linux/graphics_sync.cpp
 * @brief Keep captured producer buffers leased until asynchronous GL reads finish.
 */
#include "graphics.h"

using namespace std::literals;

namespace egl {
  source_read_queue_t::~source_read_queue_t() {
    if (!worker.joinable()) {
      return;
    }
    // Teardown also supplies a safe fallback if a driver's client wait failed.
    // The context is still current and every source lease is still retained.
    gl::ctx.Finish();
    {
      std::lock_guard lock(mutex);
      stopping = true;
    }
    changed.notify_all();
    worker.join();
  }

  void source_read_queue_t::retain(EGLDisplay display, std::shared_ptr<void> image) {
    if (!image) {
      return;
    }
    // Older EGL implementations and resource exhaustion must remain correct.
    if (!eglCreateSync || !eglClientWaitSync || !eglDestroySync) {
      gl::ctx.Finish();
      return;
    }
    auto fence = eglCreateSync(display, EGL_SYNC_FENCE, nullptr);
    if (fence == EGL_NO_SYNC) {
      BOOST_LOG(warning) << "Couldn't fence captured image reads; waiting for GL completion"sv;
      gl::ctx.Finish();
      return;
    }
    // ClientWaitSync runs without a current context, so flush on this thread.
    gl::ctx.Flush();
    try {
      if (!worker.joinable()) {
        worker = std::thread(&source_read_queue_t::run, this);
      }
      {
        std::lock_guard lock(mutex);
        entries.push_back({display, fence, image});
      }
      changed.notify_one();
    } catch (...) {
      // Keep the lease until completion even if thread/queue allocation fails.
      gl::ctx.Finish();
      eglDestroySync(display, fence);
      BOOST_LOG(warning) << "Couldn't queue captured image fence; waited for GL completion"sv;
    }
  }

  void source_read_queue_t::run() {
    while (true) {
      entry_t entry;
      {
        std::unique_lock lock(mutex);
        changed.wait(lock, [this] {
          return stopping || !entries.empty();
        });
        if (entries.empty()) {
          return;
        }
        entry = std::move(entries.front());
        entries.pop_front();
      }
      if (eglClientWaitSync(entry.display, entry.fence, 0, EGL_FOREVER) != EGL_CONDITION_SATISFIED) {
        BOOST_LOG(error) << "Couldn't wait for captured image reads; retaining source until GL teardown"sv;
        std::unique_lock lock(mutex);
        changed.wait(lock, [this] {
          return stopping;
        });
      }
      eglDestroySync(entry.display, entry.fence);
      // entry.image releases here, after completion (or teardown's glFinish).
    }
  }

}  // namespace egl
