/**
 * @file src/porta_host.h
 * @brief Incoming session arbitration and private streaming status for Porta.
 */
#pragma once

#include <boost/property_tree/ptree_fwd.hpp>
#include <string>
#include <vector>

namespace porta {
  /**
   * @brief Check the desktop user's QLockFile once before starting an incoming stream.
   * @return True only for a readable lock naming a live process owned by this user.
   * @note Missing, malformed and stale locks allow startup; no lock is acquired or removed.
   */
  bool outgoing_session_active();

  /**
   * @brief Populate a Moonlight-visible conflict response when an outgoing stream is active.
   * @param response GameStream XML response tree; unchanged when startup is allowed.
   * @param result_element Launch/resume result element (gamesession or resume).
   * @return True when the caller must return without starting a new incoming stream.
   * @note Never called from an existing session's lifecycle or frame path.
   */
  bool reject_incoming_session(boost::property_tree::ptree &response, const char *result_element);

  /**
   * @brief Atomically publish paired client names at session lifecycle boundaries.
   * @param clients Friendly names of the currently running streaming clients.
   * @return True on success or when no supervisor requested a status file.
   * @note Called under the RTSP session lock, never on a frame/audio/input path.
   */
  bool publish_status(const std::vector<std::string> &clients);
}  // namespace porta
