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

/** @file ssl_context.hpp
 *
 * SSL context checks, for a context craft builds or one the caller supplies.
 *
 * Uses only the OpenSSL API subset that wolfSSL also provides. The consumer
 * links the TLS library.
 */

#ifndef CRAFT_SSL_CONTEXT_HPP
#define CRAFT_SSL_CONTEXT_HPP

#include "craft/ssl_config.hpp"

/* Not forward declared: OpenSSL and wolfSSL name the SSL_CTX struct
   differently. */
#include <openssl/ssl.h>

#include <iosfwd>
#include <memory>
#include <mutex>

namespace craft {

/** Why building or configuring an SSL context failed.
 *
 * Each value names the option at fault and what is wrong with it.
 */
enum class SslContextError {
  /** No failure recorded: the last attempt succeeded, or none was made. */
  none = 0,

  /* The material this node presents. */
  cert_file_unreadable,
  cert_file_not_a_certificate,
  key_file_unreadable,
  key_file_not_a_key,
  /** Also reported when the TLS library refuses the pair as it installs it. */
  private_key_mismatch,
  /* The same, for the material presented on connections this node
     initiates, when ssl_client_cert or ssl_client_key is configured. */
  client_cert_file_unreadable,
  client_cert_file_not_a_certificate,
  client_key_file_unreadable,
  client_key_file_not_a_key,
  client_private_key_mismatch,

  /* The material a peer is validated against. The store does not say whether
     the file or the directory failed. */
  ca_unusable,
  crl_unusable,

  /** This node's own certificate does not pass the validation it applies to
   * a peer. */
  own_certificate_rejected,
  /** The same, for the certificate in ssl_client_cert. */
  own_client_certificate_rejected,

  /* Material the resolved mode promises that the configuration does not
     supply. */
  verify_ca_without_ca,
  verify_ca_without_certificate,

  /* The TLS library refusing what it was handed. */
  context_allocation_failed,
  tls_version_unrecognised,
  /** tls_version names only versions below the TLS 1.2 floor, so applying it
   * would leave nothing this node is willing to negotiate. */
  tls_version_below_floor,
  tls_version_not_applied,
  certificate_load_failed,
  private_key_load_failed,
  self_signed_generation_failed,
  ca_load_failed,
  crl_load_failed,
  crl_checking_not_enabled,
  cipher_list_not_supported,
  ciphersuites_not_supported,

  /** reload_ssl_context() with nothing in force to replace. */
  no_context_in_force,
};

/** A short, stable description of @p error, for a log line or a test failure.
 *
 * Not named to_string(); see tls_mode_to_string(). */
const char* ssl_context_error_to_string(SslContextError error) noexcept;

/** Stream the description rather than the underlying number, so that a log
 * line or a failed test comparison says which reason it was. */
std::ostream& operator<<(std::ostream& os, SslContextError error);


/** How loudly the shared TLS code reports what it is doing.
 *
 * 0 off, 1 diagnostic logging, 2 also handshake and message tracing. Held
 * globally rather than passed down because the verification callbacks are
 * reached from inside the TLS library, which carries nothing of ours.
 */
void set_ssl_verbose_logging(unsigned int level) noexcept;
unsigned int ssl_verbose_logging() noexcept;

/** Write out what a certificate says, at the configured verbosity.
 *
 * @p cert_type names whose certificate it is ("peer", "own") in the message.
 * A null @p cert is nothing to report and is ignored. */
void log_certificate_details(X509* cert, const char* cert_type) noexcept;

/** Which file holds the certificate a node presents, and which holds its key.
 *
 * When only one option is set, it names both.
 */
struct CertAndKey {
  /* By value. A caller can build the SslConfig in the call itself, and the
     result must stay readable after that configuration goes. */
  std::string cert_file;
  std::string key_file;
  /** False when neither option names a file, so this node has nothing of its
   * own to present. */
  bool configured;
};

/** The material presented on connections this node accepts. */
CertAndKey resolve_cert_and_key(const SslConfig& config) noexcept;

/** Whether ssl_client_cert or ssl_client_key names a file, so that
 * connections this node initiates present material of their own. */
inline bool has_client_cert_and_key(const SslConfig& config) noexcept
{
  return !config.client_cert_file.empty() || !config.client_key_file.empty();
}

/** The material presented on connections this node initiates.
 *
 * ssl_client_cert and ssl_client_key when either is set, resolved by the same
 * rule as the pair above. Otherwise the pair above: a certificate that permits
 * both TLS roles serves both. */
CertAndKey resolve_client_cert_and_key(const SslConfig& config) noexcept;

/** Refuse a configuration that cannot deliver what it names.
 *
 * Reads the certificate and key this node presents on each side of a
 * connection, and checks that each is a pair. Loads the configured CA and
 * revocation material into a store of its own. Then, under verify_ca,
 * validates this node's own certificates against that store with
 * X509_verify_cert(), which is the call a handshake makes: one answer covers
 * the certificate's validity dates, the CA's, whether the CA chains it,
 * whether the revocation lists are loadable and current, whether they revoke
 * this node, whether the chain fits within ssl_verify_depth, and whether a
 * hashed directory delivers anything at all.
 *
 * Each certificate is validated for the role it is presented in: the one for
 * accepted connections as a TLS server, the one for initiated connections as
 * a TLS client. Under wolfSSL, which lacks X509_STORE_CTX_set_purpose(), the
 * role is not checked here.
 *
 * Builds no SSL context, so a failure can name the option it came from.
 *
 * @return SslContextError::none when the configuration is usable, otherwise
 * the option at fault and what is wrong with it, having logged the same.
 */
SslContextError validate_ssl_config(
  const SslConfig& config, TlsMode mode) noexcept;

/** The protocol versions this node will negotiate, and the features it will
 * not offer whatever the rest of the configuration says.
 *
 * tls_version is a comma separated list of canonical names. TLS 1.2 is the
 * floor: a list naming versions on both sides of it is clamped to what is
 * above it, and a list naming nothing above it is refused. An unset option is
 * the whole range the floor allows.
 *
 * Renegotiation and compression are always off.
 */
SslContextError apply_tls_version_policy(
  SSL_CTX* ctx, const SslConfig& config) noexcept;

/** The cipher suites this node will negotiate.
 *
 * Applies the configured lists, or forward secret AEAD defaults. A list that
 * selects nothing is an error.
 */
SslContextError apply_cipher_policy(
  SSL_CTX* ctx, const SslConfig& config) noexcept;

/** Load the CA material a peer certificate is validated against, and the
 * revocation lists that withdraw one that was valid.
 *
 * Turns on chain-wide revocation checking whenever any list is configured.
 * Does nothing, successfully, when neither is.
 */
SslContextError apply_ca_and_crl(SSL_CTX* ctx, const SslConfig& config) noexcept;

/** Tell a context how strictly to check the peer.
 *
 * verify_ca requires and validates a peer certificate; encrypt asks for none.
 */
void apply_peer_verification(
  SSL_CTX* ctx, const SslConfig& config, TlsMode mode) noexcept;

/** The SSL context currently in force, shared by everything that starts a
 * connection.
 *
 * A replaced context stays alive until the last connection holding it ends.
 */
class SslContextHolder {
public:
  explicit SslContextHolder(std::shared_ptr<SSL_CTX> ctx = nullptr)
    : ctx_(std::move(ctx))
  {
  }

  /** The context to use for a connection started now. */
  std::shared_ptr<SSL_CTX> get() const noexcept
  {
    std::lock_guard<std::mutex> lock(mutex_);
    return ctx_;
  }

  /** Put a new context in force. Returns the one replaced, so the caller
   * decides when to drop the last reference it holds. */
  std::shared_ptr<SSL_CTX> set(std::shared_ptr<SSL_CTX> ctx) noexcept
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ctx_.swap(ctx);
    return ctx;
  }

private:
  mutable std::mutex mutex_;
  std::shared_ptr<SSL_CTX> ctx_;
};

} /* namespace craft */

#endif // CRAFT_SSL_CONTEXT_HPP
