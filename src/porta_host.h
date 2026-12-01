/**
 * @file src/porta_host.h
 * @brief Incoming session arbitration and private streaming status for Porta.
 */
#pragma once

#include <boost/property_tree/ptree_fwd.hpp>
#include <memory>
#include <string>
#include <vector>

namespace porta {
  /**
   * @brief Check the desktop user's QLockFile once before starting an incoming stream.
   * @return True only for a readable lock naming a live process owned by this user.
   * @note Missing, malformed and stale locks allow startup; no lock is acquired or removed.
   */
  bool outgoing_session_active();

  /** @brief Shared incoming flock, released when the last pending or active owner leaves. */
  class incoming_session;

  /**
   * @brief Reserve the incoming role before checking the outgoing QLockFile.
   * @param response GameStream response populated with a conflict on failure.
   * @param result_element Launch/resume result element.
   * @return Shared reservation retained through setup and stream teardown, or null on conflict.
   */
  std::shared_ptr<incoming_session> reserve_incoming_session(boost::property_tree::ptree &response, const char *result_element);

  /**
   * @brief Atomically publish paired client names at session lifecycle boundaries.
   * @param clients Friendly names of the currently running streaming clients.
   * @return True on success or when no supervisor requested a status file.
   * @note Called under the RTSP session lock, never on a frame/audio/input path.
   */
  bool publish_status(const std::vector<std::string> &clients);
}  // namespace porta
