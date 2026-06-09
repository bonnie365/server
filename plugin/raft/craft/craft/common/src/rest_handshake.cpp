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

#include "craft/rest_handshake.hpp"
#include "craft/cluster_name.hpp"
#include "craft/logger.hpp"

#include <boost/algorithm/string.hpp>
#include <boost/archive/iterators/base64_from_binary.hpp>
#include <boost/archive/iterators/binary_from_base64.hpp>
#include <boost/archive/iterators/transform_width.hpp>
#include <sstream>
#include <algorithm>

namespace craft {

std::string RestHandshake::get_param(const std::vector<rest::parameter>& query,
                                     const std::string& key)
{
  auto it = std::find_if(query.begin(), query.end(),
    [&key](const auto& kv) { return kv.key == key; });
  if (it != query.end()) {
    return it->value;
  }
  return "";
}

std::string RestHandshake::get_param_base64(const std::vector<rest::parameter>& query,
                                            const std::string& key)
{
  auto value = get_param(query, key);
  if (!value.empty()) {
    return base64_decode(value);
  }
  return "";
}

int RestHandshake::get_param_int(const std::vector<rest::parameter>& query,
                                 const std::string& key, int default_val)
{
  auto value = get_param(query, key);
  if (!value.empty()) {
    try {
      return std::stoi(value);
    } catch (const std::exception&) {
      // Invalid integer, return default
    }
  }
  return default_val;
}

uint64_t RestHandshake::get_param_uint64(const std::vector<rest::parameter>& query,
                                         const std::string& key, uint64_t default_val)
{
  auto value = get_param(query, key);
  if (!value.empty()) {
    try {
      return std::stoull(value);
    } catch (const std::exception&) {
      // Invalid uint64, return default
    }
  }
  return default_val;
}

RestHandshake::VersionResult RestHandshake::negotiate_version(
  const std::vector<rest::parameter>& query,
  int server_min_version,
  int server_max_version)
{
  VersionResult result;
  result.negotiated_version = server_min_version;
  result.success = true;

  // Get client version parameters. `v` is the client's max/preferred
  // version; `min_v` is the client's minimum acceptable version. Both
  // form the client-supported range [client_min_version, client_version].
  int client_version = get_param_int(query, "v", server_min_version);
  int client_min_version = get_param_int(query, "min_v", server_min_version);

  // Reject only when the client and server ranges do not overlap.
  // A client max above the server max is fine: the std::min below picks
  // the highest mutually supported version.
  if (client_version < server_min_version) {
    result.success = false;
    result.error_message = "Client max version " + std::to_string(client_version) +
                          " below server min version " +
                          std::to_string(server_min_version);
    return result;
  }

  if (client_min_version > server_max_version) {
    result.success = false;
    result.error_message = "Server max version " + std::to_string(server_max_version) +
                          " below client min version " +
                          std::to_string(client_min_version);
    return result;
  }

  // Negotiate to the lower of client max version and server max version
  result.negotiated_version = std::min(client_version, server_max_version);

  return result;
}

RestHandshake::CapabilityResult RestHandshake::negotiate_capabilities(
  const std::vector<rest::parameter>& query,
  Capabilities server_caps)
{
  CapabilityResult result;

  // Get client capabilities from query parameter (default to CAP_NONE)
  result.client_caps = get_param_uint64(query, "caps", CAP_NONE);

  // Negotiate capabilities as intersection (bitwise AND)
  result.negotiated_caps = result.client_caps & server_caps;

  return result;
}

std::string RestHandshake::caps_to_string(Capabilities caps)
{
  return std::to_string(caps);
}

std::string RestHandshake::build_success_response(
  const std::map<std::string, std::string>& fields)
{
  Ptree response;
  for (const auto& [key, value] : fields) {
    response.put(key, value);
  }
  std::ostringstream oss;
  write_json(oss, response, true);
  auto result_str = oss.str();
  result_str += '\n';
  return result_str;
}

std::string RestHandshake::build_error_response(const std::string& reason)
{
  Ptree response;
  response.put("status", "error");
  response.put("message", reason);
  std::ostringstream oss;
  write_json(oss, response, true);
  auto result_str = oss.str();
  result_str += '\n';
  return result_str;
}

bool RestHandshake::validate_cluster_name(
  const std::vector<rest::parameter>& query,
  const std::optional<std::string>& local_cluster_name)
{
  auto received_cluster_name = get_param(query, "cluster_name");
  return validate_cluster_name_match(received_cluster_name, local_cluster_name);
}

std::string RestHandshake::base64_decode(const std::string& str)
{
  using namespace boost::archive::iterators;
  using It = transform_width<binary_from_base64<std::string::const_iterator>, 8, 6>;
  try {
    auto tmp = boost::algorithm::trim_right_copy_if(
      str, [](char c) { return c == '='; });
    /* After stripping '=' padding, the remaining length mod 4 must be
     * 0, 2, or 3 -- length mod 4 == 1 cannot be produced by encoding
     * any byte sequence. Boost's transform_width<binary_from_base64,
     * 8, 6> does not reliably throw on such a truncated tail: it can
     * dereference past end() while assembling the final 8-bit byte
     * from too few input bits. Reject up front rather than rely on
     * the existing catch (which only fires if Boost throws). Invalid
     * base64 characters are caught by binary_from_base64 itself and
     * surface through the catch below. */
    if (tmp.size() % 4 == 1) {
      throw std::invalid_argument(
        "base64 input length mod 4 == 1 after stripping padding");
    }
    return std::string(It(std::begin(tmp)), It(std::end(tmp)));
  } catch (const std::exception& e) {
    log_error() << "Failed to decode base64: " << str << " error: " << e.what();
    throw RuntimeError("Failed to decode base64: " + str);
  }
}

std::string RestHandshake::base64_encode(const std::string& str)
{
  using namespace boost::archive::iterators;
  using It = base64_from_binary<transform_width<std::string::const_iterator, 6, 8>>;
  auto tmp = std::string(It(std::begin(str)), It(std::end(str)));
  /* Base64 encodes in 3-byte groups producing 4 output characters. When
   * the input length is not a multiple of 3, pad with '=' so the total
   * output length is a multiple of 4. */
  return tmp.append((3 - str.size() % 3) % 3, '=');
}

} // namespace craft
