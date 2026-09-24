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

/** @file ssl_config.hpp
 *
 * The TLS posture a node was configured with, and the options it was given.
 * Free of TLS library types; see ssl_context.hpp for those.
 */

#ifndef CRAFT_SSL_CONFIG_HPP
#define CRAFT_SSL_CONFIG_HPP

#include <optional>
#include <string>
#include <string_view>

namespace craft {

/** Explicit TLS posture. */
enum class TlsMode {
  /** No TLS. Connections are plaintext. */
  disabled,
  /** TLS without peer authentication. Confidentiality only: the peer is not
   * identified, so an active man-in-the-middle is not excluded. */
  encrypt,
  /** TLS with peer certificate validation against the configured CA, required
   * on both ends. */
  verify_ca
};

/** Name of a mode, for logging and option parsing.
 *
 * Not named to_string(), which would hide SslStream's local to_string(). */
const char* tls_mode_to_string(TlsMode mode) noexcept;

/** Parse a mode name. Returns nullopt if the name is not recognised. */
std::optional<TlsMode> tls_mode_from_string(std::string_view name) noexcept;

/** Whether a mode leaves the peer unauthenticated. */
inline bool tls_mode_is_unauthenticated(TlsMode mode) noexcept
{
  return mode != TlsMode::verify_ca;
}

/** SSL/TLS configuration, as it arrives from the options. */
struct SslConfig {
  std::string cert_file;       // Path to certificate file
  std::string key_file;        // Path to private key file
  std::string client_cert_file; // Certificate for connections this node
                               // initiates. Unset: cert_file serves both.
  std::string client_key_file; // Private key for client_cert_file
  std::string ca_file;         // Path to CA certificate file
  std::string ca_path;         // Path to CA certificate directory
  std::string crl_file;        // Path to certificate revocation list file
  std::string crl_path;        // Path to directory of revocation list files
  std::string cipher_list;     // List of ciphers to use
  std::string ciphersuites;    // List of TLS 1.3 ciphersuites to use
  std::string tls_versions;    // Comma-separated list of TLS versions (e.g.,
                               // "TLSv1.2,TLSv1.3")
  bool verify_server_cert = false; // Deprecated: superseded by tls_mode
  std::optional<TlsMode> tls_mode; // Explicit posture; see resolve_tls_mode()
  int verify_depth = 9;        // Maximum verification depth
  unsigned int verbose_logging = 1; // SSL verbose log level
                               // 0 - disable verbose SSL diagnostic logging
                               // 1 - enable verbose SSL diagnostic logging
                               // 2 - install SSL info callbacks
};

/** Resolve the posture a configuration asks for.
 *
 * This is the single place TLS posture is decided. An explicit
 * `config.tls_mode` wins outright. Otherwise the legacy settings are
 * translated:
 *
 *   have_ssl = false                          -> disabled
 *   have_ssl = true,  verify_server_cert = 0  -> encrypt
 *   have_ssl = true,  verify_server_cert = 1  -> verify_ca
 *
 * Certificate presence does not affect the result.
 */
TlsMode resolve_tls_mode(const SslConfig& config, bool have_ssl) noexcept;


} /* namespace craft */

#endif // CRAFT_SSL_CONFIG_HPP
