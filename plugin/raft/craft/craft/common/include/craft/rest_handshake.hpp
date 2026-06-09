/*
 * Copyright (C) 2026 MariaDB plc
 *
 * This file is dual licensed under GPLv2 and a Commercial License.
 * You may choose to use this file under either license.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see
 * <https://www.gnu.org/licenses/>.
 */

/** @file rest_handshake.hpp
 *
 * Unified REST-like handshake utilities for protocol handshakes.
 * Provides common functionality for RPC, Log Server, and SST protocols.
 */

#ifndef CRAFT_REST_HANDSHAKE_HPP
#define CRAFT_REST_HANDSHAKE_HPP

#include "craft/rest.hpp"
#include "craft/ptree.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace craft {

/**
 * Capability bitmask type for protocol feature negotiation.
 *
 * Capabilities are negotiated during handshake to enable features without
 * requiring a protocol version bump. The negotiated capability set is the
 * intersection (bitwise AND) of both sides' capabilities.
 *
 * Each protocol (RPC, SST, Log Server) has its own capability namespace.
 * Currently no capabilities are defined for any protocol (all zeros).
 * Future capabilities will be added as needed.
 */
using Capabilities = uint64_t;

/**
 * No capabilities defined yet.
 */
constexpr Capabilities CAP_NONE = 0;

class RestHandshake {
public:
  /**
   * Get query parameter value (plain text).
   *
   * @param query Parsed query parameters
   * @param key Parameter key
   * @return Parameter value or empty string if not found
   */
  static std::string get_param(const std::vector<rest::parameter>& query,
                               const std::string& key);

  /**
   * Get query parameter value (base64 decoded).
   *
   * @param query Parsed query parameters
   * @param key Parameter key
   * @return Decoded parameter value or empty string if not found
   */
  static std::string get_param_base64(const std::vector<rest::parameter>& query,
                                      const std::string& key);

  /**
   * Get query parameter value as integer.
   *
   * @param query Parsed query parameters
   * @param key Parameter key
   * @param default_val Default value if not found or invalid
   * @return Parameter value as integer or default_val
   */
  static int get_param_int(const std::vector<rest::parameter>& query,
                          const std::string& key, int default_val);

  /**
   * Get query parameter value as uint64_t (for capability bitmasks).
   *
   * @param query Parsed query parameters
   * @param key Parameter key
   * @param default_val Default value if not found or invalid
   * @return Parameter value as uint64_t or default_val
   */
  static uint64_t get_param_uint64(const std::vector<rest::parameter>& query,
                                   const std::string& key, uint64_t default_val);

  /**
   * Version negotiation result.
   */
  struct VersionResult {
    int negotiated_version;
    std::string error_message;
    bool success;
  };

  /**
   * Negotiate protocol version.
   *
   * @param query Parsed query parameters
   * @param server_min_version Minimum version supported by server
   * @param server_max_version Maximum version supported by server
   * @return VersionResult with negotiated version or error
   */
  static VersionResult negotiate_version(
    const std::vector<rest::parameter>& query,
    int server_min_version,
    int server_max_version);

  /**
   * Capability negotiation result.
   */
  struct CapabilityResult {
    Capabilities client_caps;      // Client's advertised capabilities
    Capabilities negotiated_caps;  // Intersection of client and server caps
  };

  /**
   * Negotiate capabilities.
   *
   * The negotiated capability set is the intersection (bitwise AND) of
   * client and server capabilities. This ensures both sides support
   * any enabled feature.
   *
   * @param query Parsed query parameters (looks for "caps" parameter)
   * @param server_caps Server's supported capabilities
   * @return CapabilityResult with client and negotiated capabilities
   */
  static CapabilityResult negotiate_capabilities(
    const std::vector<rest::parameter>& query,
    Capabilities server_caps);

  /**
   * Format capabilities as a string for handshake response.
   *
   * @param caps Capabilities bitmask
   * @return String representation of capabilities (decimal)
   */
  static std::string caps_to_string(Capabilities caps);

  /**
   * Build success JSON response.
   *
   * @param fields Key-value pairs to include in response
   * @return JSON response string with newline
   */
  static std::string build_success_response(
    const std::map<std::string, std::string>& fields);

  /**
   * Build error JSON response.
   *
   * @param reason Error reason message
   * @return JSON error response string with newline
   */
  static std::string build_error_response(const std::string& reason);

  /**
   * Validate cluster name.
   *
   * @param query Parsed query parameters
   * @param local_cluster_name Local cluster name (optional)
   * @return true if cluster name is valid and matches, false otherwise
   */
  static bool validate_cluster_name(
    const std::vector<rest::parameter>& query,
    const std::optional<std::string>& local_cluster_name);

  /**
   * Base64 decode a string.
   *
   * @param str Base64 encoded string
   * @return Decoded string
   */
  static std::string base64_decode(const std::string& str);

  /**
   * Base64 encode a string.
   *
   * @param str String to encode
   * @return Base64 encoded string
   */
  static std::string base64_encode(const std::string& str);
};

} // namespace craft

#endif // CRAFT_REST_HANDSHAKE_HPP
