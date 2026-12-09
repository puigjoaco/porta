/**
 * @file src/camera.cpp
 * @brief Decode bounded phone H.264 frames with system ffmpeg into v4l2loopback.
 */
#include "camera.h"

#include "capture_demand.h"
#include "logging.h"
#ifdef __linux__
  #include <array>
  #include <atomic>
  #include <condition_variable>
  #include <fcntl.h>
  #include <filesystem>
  #include <fstream>
  #include <mutex>
  #include <nlohmann/json.hpp>
  #include <poll.h>
  #include <signal.h>
  #include <spawn.h>
  #include <cstring>
  #include <linux/videodev2.h>
  #include <sys/ioctl.h>
  #include <sys/stat.h>
  #include <sys/wait.h>
  #include <thread>
  #include <unistd.h>
extern char **environ;  ///< Child inherits only the host environment.

namespace camera {
  namespace {
    std::atomic_bool claimed = false;  ///< One session owns the fixed camera device.
    std::mutex readiness_mutex;  ///< Protect cached capability and resolved device.
    status_t readiness {false, "not_prepared"};  ///< Refreshed outside control/RTSP callbacks.
    std::string prepared_device;  ///< Validated device belonging to this Porta runtime.
    /// v4l2loopback (0.12.6+) private event: count is 1 while a reader streams, else 0.
    constexpr uint32_t client_usage_event = V4L2_EVENT_PRIVATE_START + 0x08E00000 + 1;
    constexpr auto demand_hangover = std::chrono::seconds(3);  ///< Keep sending after the last reader leaves.

    /** @brief Read a small root-owned JSON file without following a substituted symlink. */
    nlohmann::json read_root_json(const char *path, uid_t owner) {
      int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
      if (fd < 0) {
        return nullptr;
      }
      struct stat info {};
      std::array<char, 4096> bytes;
      const bool safe = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == owner &&
                        !(info.st_mode & 0022) && info.st_size > 0 && info.st_size < static_cast<off_t>(bytes.size());
      const auto count = safe ? read(fd, bytes.data(), bytes.size()) : -1;
      close(fd);
      return count == info.st_size && count > 0 ? nlohmann::json::parse(bytes.data(), bytes.data() + count, nullptr, false) : nlohmann::json(nullptr);
    }

    /** @brief Snapshot the already validated path; no device or filesystem access. */
    std::string device_path() {
      std::lock_guard lock(readiness_mutex);
      return readiness.ready ? prepared_device : std::string {};
    }

    /** @brief Worker owns decoder, all pipes and all device I/O. */
    class receiver_impl final: public receiver_t {
    public:
      explicit receiver_impl(std::string test_device = {}, bool demand = false, bool automatic = false):
          automatic(automatic),
          test_device(std::move(test_device)),
          worker([this] {
            if (this->automatic) {
              std::lock_guard lock(mutex);
              gate.negotiate();
            }
            run();
          }) {
        if (demand) {
          watcher = std::thread([this] {
            monitor();
          });
        }
      }  ///< Start asynchronous discovery and, with demand, reader monitoring.

      /** @brief Join the worker after it blacks, closes and reaps its children. */
      ~receiver_impl() override {
        {
          std::lock_guard lock(mutex);
          quitting = true;
        }
        wake.notify_one();
        worker.join();
        if (watcher.joinable()) {
          watcher.join();
        }
        claimed = false;
      }

      std::optional<bool> take_demand() override {
        std::lock_guard lock(mutex);
        // Never pause before apps can discover the device: with exclusive caps it
        // only appears once a writer streams (decoder or placeholder). Resume is never held.
        return (monitored || automatic) ? gate.take(microphone::clock::now(), published) : std::nullopt;
      }

      /**
       * @brief Reassemble bounded chunks and queue complete access units.
       * @param c Validated data chunk or sequenced stop.
       */
      void push(chunk_t c) override {
        std::lock_guard lock(mutex);
        if (!c.stop) {
          last_packet = microphone::clock::now();
        }
        auto f = push_with_demand(assembler, gate, std::move(c), microphone::clock::now());
        if (!f) {
          return;
        }
        // Clearing queued dependent frames requires an IDR, never resume at a P frame.
        if (f->stop || frames.size() >= 3) {
          frames.clear();
          if (f->stop || !f->keyframe) {
            assembler.invalidate();
          }
          ++generation;
          if (!f->stop && !f->keyframe) {
            return;
          }
        }
        frames.push_back(std::move(*f));
        wake.notify_one();
      }

    private:
      /** @brief Reap with a bounded grace period, killing a stalled task-owned child. */
      void reap() {
        if (input >= 0) {
          close(input);
          input = -1;
        }
        if (child <= 0) {
          standby = false;
          return;
        }
        if (standby) {
          // The placeholder never exits on its own; replacing it must not wait.
          kill(child, SIGKILL);
          standby = false;
        }
        auto until = microphone::clock::now() + std::chrono::milliseconds(400);
        while (true) {
          auto result = waitpid(child, nullptr, WNOHANG);
          if (result == child || (result < 0 && errno == ECHILD)) {
            break;
          }
          if (result < 0 && errno == EINTR) {
            continue;
          }
          if (result < 0 || microphone::clock::now() >= until) {
            kill(child, SIGKILL);
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
            break;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        BOOST_LOG(debug) << "Phone camera reaped ffmpeg pid=" << child;
        child = -1;
      }

      /**
       * @brief Spawn ffmpeg with no shell and no inherited camera input pipe ends.
       * @param args Complete argument vector including program name.
       * @param pipe_input Whether to create a nonblocking compressed-input pipe.
       * @return True if the child was started.
       */
      bool spawn(std::vector<std::string> args, bool pipe_input) {
        int fds[2] {-1, -1};
        if (pipe_input && pipe2(fds, O_CLOEXEC) != 0) {
          return false;
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        if (pipe_input) {
          posix_spawn_file_actions_adddup2(&actions, fds[0], STDIN_FILENO);
          posix_spawn_file_actions_addclose(&actions, fds[0]);
          posix_spawn_file_actions_addclose(&actions, fds[1]);
        } else {
          posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        }
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        std::vector<char *> argv;
        for (auto &a : args) {
          argv.push_back(a.data());
        }
        argv.push_back(nullptr);
        auto error = posix_spawn(&child, "/usr/bin/ffmpeg", &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        if (fds[0] >= 0) {
          close(fds[0]);
        }
        if (error) {
          if (fds[1] >= 0) {
            close(fds[1]);
          }
          child = -1;
          return false;
        }
        std::error_code path_error;
        BOOST_LOG(debug) << "Phone camera ffmpeg pid=" << child << " cwd=" << std::filesystem::current_path(path_error).string();
        if (pipe_input) {
          input = fds[1];
          fcntl(input, F_SETFL, fcntl(input, F_GETFL) | O_NONBLOCK);
        }
        return true;
      }

      /**
       * @brief Restart the external decoder only at a complete IDR.
       * @param degrees Clockwise rotation to upright.
       * @return True if the decoder process started.
       */
      bool start(uint16_t degrees) {
        reap();
        rotation = degrees;
        std::string filter;
        if (degrees == 90) {
          filter = "transpose=clock,";
        } else if (degrees == 180) {
          filter = "hflip,vflip,";
        } else if (degrees == 270) {
          filter = "transpose=cclock,";
        }
        filter += "scale=1280:720:force_original_aspect_ratio=increase,crop=1280:720,setsar=1";
        return spawn({"/usr/bin/ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-fflags", "+discardcorrupt", "-flags", "low_delay", "-threads", "1", "-probesize", "32", "-analyzeduration", "0", "-f", "h264", "-r", "30", "-i", "pipe:0", "-vf", filter, "-threads", "1", "-pix_fmt", "yuv420p", "-c:v", "rawvideo", "-fps_mode", "passthrough", "-f", "v4l2", device}, true);
      }

      /**
       * @brief Keep a black writer streaming while capture demand paused the client.
       *
       * With exclusive caps, apps only discover and can only start reading the
       * device while a writer streams. The placeholder keeps it discoverable at
       * 5 fps of local black, with no network data; an IDR replaces it at once.
       */
      void hold() {
        reap();
        shown = false;
        if (spawn({"/usr/bin/ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-re", "-f", "lavfi", "-i", "color=c=black:s=1280x720:r=5", "-threads", "1", "-pix_fmt", "yuv420p", "-c:v", "rawvideo", "-f", "v4l2", device}, false)) {
          standby = true;
        }
      }

      /** @brief Send black on explicit off, input idle and teardown, then release the device. */
      void stop() {
        bool was_active = shown;
        shown = false;
        reap();
        if (was_active && spawn({"/usr/bin/ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", "color=c=black:s=1280x720:r=30", "-frames:v", "3", "-threads", "1", "-pix_fmt", "yuv420p", "-c:v", "rawvideo", "-f", "v4l2", device}, false)) {
          reap();
        }
      }

      /**
       * @brief Bound time spent writing a compressed frame to a failed decoder.
       * @param data Complete Annex-B access unit.
       * @return True if every byte was written within the deadline.
       */
      bool write(const std::string &data) {
        auto until = microphone::clock::now() + std::chrono::milliseconds(100);
        size_t offset = 0;
        while (offset < data.size()) {
          if (microphone::clock::now() >= until) {
            return false;
          }
          pollfd fd {input, POLLOUT, 0};
          auto ready = poll(&fd, 1, 10);
          if (ready < 0 && errno == EINTR) {
            continue;
          }
          if (ready < 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            return false;
          }
          if (!ready) {
            continue;
          }
          auto n = ::write(input, data.data() + offset, data.size() - offset);
          if (n > 0) {
            offset += n;
          } else if (n < 0 && errno != EAGAIN && errno != EINTR) {
            return false;
          }
        }
        return true;
      }

      /** @brief Legacy senders fail open on monitor loss; automatic cameras release until observations return. */
      void lost() {
        std::lock_guard lock(mutex);
        if (monitored) {
          gate.consumers(!automatic, microphone::clock::now());
        }
      }

      /** @brief Track v4l2loopback readers through its client-usage event; never touches frames. */
      void monitor() {
        int fd = -1;
        std::string opened;
        auto retry = microphone::clock::now();
        bool warned = false;
        while (true) {
          {
            std::lock_guard lock(mutex);
            if (quitting) {
              break;
            }
          }
          auto path = test_device.empty() ? device_path() : test_device;
          if (fd >= 0 && path != opened) {
            close(fd);
            fd = -1;
            lost();
          }
          if (fd < 0 && !path.empty() && microphone::clock::now() >= retry) {
            fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            v4l2_event_subscription subscription {};
            subscription.type = client_usage_event;
            subscription.flags = V4L2_EVENT_SUB_FL_SEND_INITIAL;
            if (fd >= 0 && ioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &subscription) == 0) {
              opened = path;
              std::lock_guard lock(mutex);
              monitored = true;
            } else {
              if (fd >= 0) {
                close(fd);
                fd = -1;
              }
              retry = microphone::clock::now() + std::chrono::seconds(1);
              if (!warned) {
                warned = true;
                BOOST_LOG(info) << (automatic ? "Camera demand unavailable; automatic camera stays released" :
                                                "Phone camera demand unavailable; camera streams continuously");
              }
            }
          }
          if (fd < 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
          }
          {
            // Exclusive caps report CAPTURE exactly while a writer streams, as apps see it.
            v4l2_capability capability {};
            const bool capture = ioctl(fd, VIDIOC_QUERYCAP, &capability) == 0 &&
                                 (capability.device_caps & V4L2_CAP_VIDEO_CAPTURE);
            std::lock_guard lock(mutex);
            published = capture;
          }
          pollfd watch {fd, POLLPRI, 0};
          auto ready = poll(&watch, 1, 100);
          if (ready > 0 && (watch.revents & POLLPRI)) {
            v4l2_event event {};
            while (ioctl(fd, VIDIOC_DQEVENT, &event) == 0) {
              if (event.type == client_usage_event) {
                uint32_t count;
                std::memcpy(&count, event.u.data, sizeof(count));
                std::lock_guard lock(mutex);
                gate.consumers(count != 0, microphone::clock::now());
              }
            }
          } else if (ready > 0 && (watch.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            close(fd);
            fd = -1;
            retry = microphone::clock::now() + std::chrono::seconds(1);
            lost();
          }
        }
        if (fd >= 0) {
          close(fd);
        }
      }

      /** @brief Use cached readiness and run bounded frame processing until session teardown. */
      void run() {
        // A dead ffmpeg must never deliver SIGPIPE to Sunshine.
        sigset_t signals;
        sigemptyset(&signals);
        sigaddset(&signals, SIGPIPE);
        pthread_sigmask(SIG_BLOCK, &signals, nullptr);
        uint64_t seen_generation = 0;
        bool need_idr = true;
        while (true) {
          std::optional<frame_t> f;
          bool idle = false;
          {
            std::unique_lock lock(mutex);
            wake.wait_for(lock, std::chrono::milliseconds(50), [&] {
              return quitting || !frames.empty();
            });
            if (quitting) {
              break;
            }
            if (generation != seen_generation) {
              need_idr = true;
              seen_generation = generation;
            }
            idle = microphone::clock::now() - last_packet > std::chrono::seconds(1);
            if (!frames.empty()) {
              f = std::move(frames.front());
              frames.pop_front();
            }
          }
          auto resolved = test_device.empty() ? device_path() : test_device;
          if (device != resolved) {
            stop();
            device = std::move(resolved);
            need_idr = true;
          }
          if (device.empty()) {
            std::lock_guard lock(mutex);
            frames.clear();
            assembler.invalidate();
            continue;
          }
          if (!f) {
            bool keep = false;
            if (idle) {
              std::lock_guard lock(mutex);
              keep = (monitored || automatic) && gate.is_armed();
            }
            if (keep && !standby) {
              // Paused by demand (or stalled while armed): stay discoverable.
              hold();
              need_idr = true;
              std::lock_guard lock(mutex);
              assembler.invalidate();
            } else if (!keep && (shown || standby) && idle) {
              stop();
              need_idr = true;
              std::lock_guard lock(mutex);
              assembler.invalidate();
            }
            continue;
          }
          if (f->stop) {
            if (automatic) hold();
            else stop();
            need_idr = true;
            continue;
          }
          if ((need_idr || child <= 0 || standby || rotation != f->rotation) && !f->keyframe) {
            continue;
          }
          if (child <= 0 || standby || rotation != f->rotation) {
            if (!start(f->rotation)) {
              need_idr = true;
              continue;
            }
            shown = true;
          }
          if (!write(f->data)) {
            reap();
            need_idr = true;
            std::lock_guard lock(mutex);
            frames.clear();
            assembler.invalidate();
          } else {
            need_idr = false;
          }
        }
        stop();
      }

      std::mutex mutex;  ///< Protect reassembly and the bounded output queue.
      std::condition_variable wake;  ///< Worker notification.
      assembler_t assembler;  ///< At most one 384 KiB frame.
      std::deque<frame_t> frames;  ///< At most three complete frames.
      bool quitting = false;  ///< Lifecycle flag under mutex.
      microphone::clock::time_point last_packet {};  ///< Last input activity, including P frames suppressed after loss.
      uint64_t generation = 0;  ///< Queue loss forces decoder recovery.
      std::string device;  ///< Discovered by the exact sysfs card label.
      int input = -1;  ///< Nonblocking child input, worker only.
      pid_t child = -1;  ///< Owned decoder/black-generator process, worker only.
      uint16_t rotation = 0;  ///< Current decoder rotation.
      bool shown = false;  ///< The device may still show a phone image that stop() must black out, worker only.
      bool standby = false;  ///< The child is the paused-demand black placeholder, worker only.
      capture_demand::gate_t gate {demand_hangover};  ///< Pause/resume decisions, under mutex.
      bool monitored = false;  ///< Reader events were subscribed at least once, under mutex.
      bool published = false;  ///< Apps can discover the device (CAPTURE caps), under mutex.
      bool automatic = false;  ///< Negotiated demand without receiving a first frame; immutable.
      std::string test_device;  ///< Explicit test-only factory path, empty in production.
      std::thread worker;  ///< Joined before session resources disappear.
      std::thread watcher;  ///< Reader monitor, only with negotiated demand.
    };
  }  // namespace

  bool available() {
    std::lock_guard lock(readiness_mutex);
    return readiness.ready;
  }

  status_t status() {
    std::lock_guard lock(readiness_mutex);
    return readiness;
  }

  /** @brief Probe injectable filesystem boundaries on the maintenance worker. */
  void refresh_paths(const std::filesystem::path &runtime, const std::filesystem::path &sysfs_root, const std::filesystem::path &device_root, const std::filesystem::path &ffmpeg, uid_t owner) {
    status_t next {false, "device_unavailable"};
    std::string path;
    try {
  #ifdef SUNSHINE_BUILD_PORTA
      auto provision = read_root_json((runtime / "status.json").c_str(), owner);
      if (provision.is_object() && provision.value("ready", false) == false) {
        auto error = provision.value("error", std::string("provision_failed"));
        if (error != "ffmpeg_missing") {
          throw std::runtime_error(error.size() <= 256 ? error : "provision_failed");
        }
      }
      auto manifest = read_root_json((runtime / "device.json").c_str(), owner);
      auto number = manifest.at("number").get<int>();
      if (number < 0) {
        throw std::runtime_error("device_unavailable");
      }
      auto entry = sysfs_root / ("video" + std::to_string(number));
      path = (device_root / ("video" + std::to_string(number))).string();
      struct stat sysfs {}, node {};
      std::ifstream name(entry / "name");
      std::string label;
      std::getline(name, label);
      if (label != "Porta Camera" || stat(entry.c_str(), &sysfs) || stat(path.c_str(), &node) ||
          !S_ISCHR(node.st_mode) || manifest.at("sysfs_inode") != sysfs.st_ino || manifest.at("rdev") != node.st_rdev) {
        throw std::runtime_error("device_identity_mismatch");
      }
  #else
      std::error_code ec;
      for (auto entry = std::filesystem::directory_iterator(sysfs_root, ec);
           !ec && entry != std::filesystem::directory_iterator();
           entry.increment(ec)) {
        std::ifstream name(entry->path() / "name");
        std::string label;
        std::getline(name, label);
        if (label == "Sunshine Camera") {
          path = (device_root / entry->path().filename()).string();
          break;
        }
      }
  #endif
      if (path.empty() || access(path.c_str(), R_OK | W_OK)) {
        throw std::runtime_error("device_unavailable");
      }
      if (access(ffmpeg.c_str(), X_OK)) {
        throw std::runtime_error("ffmpeg_missing");
      }
      next = {true, {}};
    } catch (const nlohmann::json::exception &) {
      next.error = "manifest_invalid";
    } catch (const std::exception &error) {
      next.error = error.what();
    }
    std::lock_guard lock(readiness_mutex);
    if (readiness.ready != next.ready || readiness.error != next.error) {
      BOOST_LOG(info) << "Camera " << (next.ready ? "ready" : "unavailable: " + next.error);
    }
    readiness = std::move(next);
    prepared_device = readiness.ready ? std::move(path) : std::string {};
  }

  void refresh() {
    refresh_paths("/run/porta-camera", "/sys/class/video4linux", "/dev", "/usr/bin/ffmpeg", 0);
  }

  std::unique_ptr<receiver_t> create(bool demand, bool automatic) {
    if (claimed.exchange(true)) {
      return nullptr;
    }
    try {
      return std::make_unique<receiver_impl>(std::string {}, demand, automatic);
    } catch (...) {
      claimed = false;
      throw;
    }
  }
  #ifdef SUNSHINE_TESTS
  void refresh_for_test(const std::string &runtime, const std::string &sysfs, const std::string &dev, const std::string &ffmpeg, unsigned owner) {
    refresh_paths(runtime, sysfs, dev, ffmpeg, owner);
  }

  std::unique_ptr<receiver_t> create_for_test(const std::string &device, bool demand) {
    if (claimed.exchange(true)) {
      return nullptr;
    }
    try {
      return std::make_unique<receiver_impl>(device, demand);
    } catch (...) {
      claimed = false;
      throw;
    }
  }
  #endif
}  // namespace camera
#else
namespace camera {
  bool available() {
    return false;
  }

  void refresh() {}

  status_t status() {
    return {false, "unsupported_platform"};
  }

  std::unique_ptr<receiver_t> create(bool, bool) {
    return nullptr;
  }
}  // namespace camera
#endif
