/**
 * @file src/porta_host.cpp
 * @brief Per-user streaming role checks and atomic, credential-free host status.
 */
#include "porta_host.h"

#include "camera.h"

#include <array>
#include <boost/property_tree/ptree.hpp>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <signal.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace porta {
  bool outgoing_session_active() {
    const auto runtime = std::getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime) {
      return false;
    }
    const auto path = std::filesystem::path(runtime) / "porta-outgoing.lock";
    const auto fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
      return false;
    }
    // Bound parsing and never wait on a FIFO or follow a substituted symlink.
    std::array<char, 4096> buffer;
    struct stat status {};
    const bool readable = fstat(fd, &status) == 0 && S_ISREG(status.st_mode) &&
                          status.st_uid == getuid() && status.st_size > 0 && status.st_size < static_cast<off_t>(buffer.size());
    ssize_t size = -1;
    if (readable) {
      do {
        size = read(fd, buffer.data(), buffer.size());
      } while (size < 0 && errno == EINTR);
    }
    close(fd);
    if (size <= 0 || size != status.st_size || buffer[size - 1] != '\n') {
      return false;
    }
    const std::string content(buffer.data(), size);
    if (content.find('\0') != std::string::npos) {
      return false;
    }
    std::istringstream input {content};
    std::vector<std::string> fields;
    std::string line;
    while (std::getline(input, line)) {
      fields.push_back(line);
    }
    // Qt <= 5.9 wrote pid/app/hostname; newer Qt adds machine-id and boot-id.
    if (fields.size() < 3 || fields.size() > 5 || fields[1].empty()) {
      return false;
    }
    pid_t pid = 0;
    const auto parsed = std::from_chars(fields[0].data(), fields[0].data() + fields[0].size(), pid);
    if (parsed.ec != std::errc() || parsed.ptr != fields[0].data() + fields[0].size() || pid <= 0) {
      return false;
    }
    if (fields.size() == 5 && !fields[4].empty()) {
      std::ifstream boot_file {"/proc/sys/kernel/random/boot_id"};
      std::string boot;
      if (std::getline(boot_file, boot) && !boot.empty() && fields[4] != boot) {
        return false;
      }
    }
    const auto process = std::filesystem::path("/proc") / std::to_string(pid);
    if (stat(process.c_str(), &status) != 0 || status.st_uid != getuid() || kill(pid, 0) != 0) {
      return false;
    }
    // Match QLockFile's executable identity check to reject common PID reuse.
    std::error_code error;
    auto executable = std::filesystem::read_symlink(process / "exe", error).filename().string();
    const std::string deleted_suffix = " (deleted)";
    if (executable.ends_with(deleted_suffix)) {
      executable.resize(executable.size() - deleted_suffix.size());
    }
    return !error && !executable.empty() && executable == fields[1];
  }

  bool reject_incoming_session(boost::property_tree::ptree &response, const char *result_element) {
    if (!outgoing_session_active()) {
      return false;
    }
    response.put("root.<xmlattr>.status_code", 409);
    response.put("root.<xmlattr>.status_message", "Este equipo está conectado a otro dispositivo");
    response.put(std::string("root.") + result_element, 0);
    return true;
  }

  bool publish_status(const std::vector<std::string> &clients) {
    const auto path = std::getenv("PORTA_HOST_STATUS_FILE");
    if (!path || !*path) {
      return true;
    }
    // The supervisor creates the private directory. Never manufacture a public
    // fallback file when that directory is unavailable.
    std::ifstream proc {"/proc/self/stat"};
    std::string line;
    std::getline(proc, line);
    const auto end = line.rfind(')');
    if (end == std::string::npos) {
      return false;
    }
    std::istringstream fields {line.substr(end + 1)};
    std::string start_ticks;
    for (int index = 0; index <= 19; ++index) {
      if (!(fields >> start_ticks)) {
        return false;
      }
    }
    const auto camera_status = camera::status();
    const auto content = nlohmann::json {{"schema_version", 1}, {"pid", getpid()}, {"start_ticks", start_ticks}, {"clients", clients}, {"camera_ready", camera_status.ready}, {"camera_error", camera_status.error.empty() ? nlohmann::json(nullptr) : nlohmann::json(camera_status.error)}}
                           .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    auto temporary = std::string(path) + ".XXXXXX";
    const auto fd = mkostemp(temporary.data(), O_CLOEXEC);
    if (fd < 0) {
      return false;
    }
    size_t written = 0;
    while (written < content.size()) {
      auto result = write(fd, content.data() + written, content.size() - written);
      if (result < 0 && errno == EINTR) {
        continue;
      }
      if (result <= 0) {
        close(fd);
        unlink(temporary.c_str());
        return false;
      }
      written += result;
    }
    close(fd);
    auto success = rename(temporary.c_str(), path) == 0;
    if (!success) {
      unlink(temporary.c_str());
    }
    return success;
  }
}  // namespace porta
