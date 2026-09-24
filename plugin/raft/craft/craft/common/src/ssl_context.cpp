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

/** @file ssl_context.cpp
 *
 * See ssl_context.hpp.
 */

#include "craft/ssl_context.hpp"

#include "craft/logger.hpp"

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cctype>
#include <iterator>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>

namespace {

/* Global: the verification callbacks get no user data from the TLS
   library. */
std::atomic<unsigned int> g_ssl_verbose_logging { 1 };

} // anonymous namespace

void craft::set_ssl_verbose_logging(unsigned int level) noexcept
{
  g_ssl_verbose_logging.store(level, std::memory_order_relaxed);
}

unsigned int craft::ssl_verbose_logging() noexcept
{
  return g_ssl_verbose_logging.load(std::memory_order_relaxed);
}

/** Helper function to log certificate details */
void craft::log_certificate_details(X509* cert, const char* cert_type) noexcept
{
  if (ssl_verbose_logging() == 0 || !cert) {
    return;
  }

  char* subject = X509_NAME_oneline(X509_get_subject_name(cert), nullptr, 0);
  char* issuer = X509_NAME_oneline(X509_get_issuer_name(cert), nullptr, 0);

  craft::log_info() << "SSL " << cert_type << " certificate details:";
  if (subject) {
    craft::log_info() << "  Subject: " << subject;
    OPENSSL_free(subject);
  }
  if (issuer) {
    craft::log_info() << "  Issuer: " << issuer;
    OPENSSL_free(issuer);
  }

  // Log validity period
  BIO* bio = BIO_new(BIO_s_mem());
  if (bio) {
    ASN1_TIME_print(bio, X509_get_notBefore(cert));
    char* not_before = nullptr;
    long len = BIO_get_mem_data(bio, &not_before);
    if (not_before && len > 0) {
      std::string not_before_str(not_before, static_cast<size_t>(len));
      craft::log_info() << "  Valid from: " << not_before_str;
    }
    BIO_free(bio);
  }

  bio = BIO_new(BIO_s_mem());
  if (bio) {
    ASN1_TIME_print(bio, X509_get_notAfter(cert));
    char* not_after = nullptr;
    long len = BIO_get_mem_data(bio, &not_after);
    if (not_after && len > 0) {
      std::string not_after_str(not_after, static_cast<size_t>(len));
      craft::log_info() << "  Valid until: " << not_after_str;
    }
    BIO_free(bio);
  }

  // Log serial number
  ASN1_INTEGER* serial = X509_get_serialNumber(cert);
  if (serial) {
    BIGNUM* bn = ASN1_INTEGER_to_BN(serial, nullptr);
    if (bn) {
      char* serial_str = BN_bn2hex(bn);
      if (serial_str) {
        craft::log_info() << "  Serial: " << serial_str;
        OPENSSL_free(serial_str);
      }
      BN_free(bn);
    }
  }
}

const char* craft::ssl_context_error_to_string(SslContextError error) noexcept
{
  // No default label: a value added to the enum without a description here is
  // a compile error rather than an "unknown" that reaches a log line.
  switch (error) {
  case SslContextError::none:
    return "no error";
  case SslContextError::cert_file_unreadable:
    return "the configured certificate file cannot be read";
  case SslContextError::cert_file_not_a_certificate:
    return "the configured certificate file holds no certificate";
  case SslContextError::key_file_unreadable:
    return "the configured private key file cannot be read";
  case SslContextError::key_file_not_a_key:
    return "the configured private key file holds no unencrypted private key";
  case SslContextError::private_key_mismatch:
    return "the private key does not match the certificate";
  case SslContextError::client_cert_file_unreadable:
    return "the configured client certificate file cannot be read";
  case SslContextError::client_cert_file_not_a_certificate:
    return "the configured client certificate file holds no certificate";
  case SslContextError::client_key_file_unreadable:
    return "the configured client private key file cannot be read";
  case SslContextError::client_key_file_not_a_key:
    return "the configured client private key file holds no unencrypted "
           "private key";
  case SslContextError::client_private_key_mismatch:
    return "the client private key does not match the client certificate";
  case SslContextError::ca_unusable:
    return "the CA material in ssl_ca and ssl_ca_path cannot be loaded";
  case SslContextError::crl_unusable:
    return "the revocation lists in ssl_crl and ssl_crl_path cannot be used";
  case SslContextError::own_certificate_rejected:
    return "this node's own certificate does not pass the validation it "
           "applies to a peer";
  case SslContextError::own_client_certificate_rejected:
    return "this node's own client certificate does not pass the validation "
           "it applies to a peer";
  case SslContextError::verify_ca_without_ca:
    return "TLS mode 'verify_ca' is configured with neither ssl_ca nor "
           "ssl_ca_path";
  case SslContextError::verify_ca_without_certificate:
    return "TLS mode 'verify_ca' is configured with neither ssl_cert nor "
           "ssl_key";
  case SslContextError::context_allocation_failed:
    return "the TLS library could not allocate a context";
  case SslContextError::tls_version_unrecognised:
    return "tls_version names no TLS version this build recognises";
  case SslContextError::tls_version_below_floor:
    return "tls_version names only versions below the TLS 1.2 floor";
  case SslContextError::tls_version_not_applied:
    return "the TLS library refused the tls_version range";
  case SslContextError::certificate_load_failed:
    return "the TLS library could not load the certificate";
  case SslContextError::private_key_load_failed:
    return "the TLS library could not load the private key";
  case SslContextError::self_signed_generation_failed:
    return "no certificate is configured and one could not be generated";
  case SslContextError::ca_load_failed:
    return "the TLS library could not load the CA certificates";
  case SslContextError::crl_load_failed:
    return "the TLS library could not load the revocation lists";
  case SslContextError::crl_checking_not_enabled:
    return "revocation checking could not be enabled";
  case SslContextError::cipher_list_not_supported:
    return "ssl_cipher selects no cipher this TLS library supports";
  case SslContextError::ciphersuites_not_supported:
    return "ssl_ciphersuites select no suite this TLS library supports";
  case SslContextError::no_context_in_force:
    return "there is no SSL context in force to reload";
  }
  return "unknown error";
}

std::ostream& craft::operator<<(std::ostream& os, SslContextError error)
{
  return os << ssl_context_error_to_string(error);
}

namespace {

/* The interface's own helpers, used by the file-local checks below. */
using craft::log_certificate_details;
using craft::ssl_verbose_logging;


/* Owning handles, so an early return cannot leak what it opened. */
struct BioDelete {
  void operator()(BIO* p) const noexcept { BIO_free(p); }
};
struct X509Delete {
  void operator()(X509* p) const noexcept { X509_free(p); }
};
struct PkeyDelete {
  void operator()(EVP_PKEY* p) const noexcept { EVP_PKEY_free(p); }
};
struct StoreDelete {
  void operator()(X509_STORE* p) const noexcept { X509_STORE_free(p); }
};
struct StoreCtxDelete {
  void operator()(X509_STORE_CTX* p) const noexcept { X509_STORE_CTX_free(p); }
};
struct X509StackDelete {
  void operator()(STACK_OF(X509)* p) const noexcept
  {
    sk_X509_pop_free(p, X509_free);
  }
};

using BioPtr = std::unique_ptr<BIO, BioDelete>;
using X509Ptr = std::unique_ptr<X509, X509Delete>;
using PkeyPtr = std::unique_ptr<EVP_PKEY, PkeyDelete>;
using StorePtr = std::unique_ptr<X509_STORE, StoreDelete>;
using StoreCtxPtr = std::unique_ptr<X509_STORE_CTX, StoreCtxDelete>;
using X509StackPtr = std::unique_ptr<STACK_OF(X509), X509StackDelete>;

/** Answer "no passphrase", so a protected key fails to load instead of
 * waiting for terminal input.
 */
int no_passphrase(char*, int, int, void*) noexcept
{
  return 0;
}

/** The options that named the certificate and the key, as the operator set
 * them. */
const char* cert_option(const craft::SslConfig& config) noexcept
{
  return config.cert_file.empty() ? "ssl_key" : "ssl_cert";
}

const char* key_option(const craft::SslConfig& config) noexcept
{
  return config.key_file.empty() ? "ssl_cert" : "ssl_key";
}

/** One certificate and key this node presents: where they are, the options
 * that named them, and the reasons a refusal of each gives. */
struct Identity {
  craft::CertAndKey files;
  const char* cert_option;
  const char* key_option;
  craft::SslContextError cert_unreadable;
  craft::SslContextError not_a_certificate;
  craft::SslContextError key_unreadable;
  craft::SslContextError not_a_key;
  craft::SslContextError mismatch;
  craft::SslContextError rejected;
};

/** The identity presented on connections this node accepts. */
Identity server_identity(const craft::SslConfig& config)
{
  using craft::SslContextError;
  return Identity { craft::resolve_cert_and_key(config), cert_option(config),
    key_option(config), SslContextError::cert_file_unreadable,
    SslContextError::cert_file_not_a_certificate,
    SslContextError::key_file_unreadable, SslContextError::key_file_not_a_key,
    SslContextError::private_key_mismatch,
    SslContextError::own_certificate_rejected };
}

/** The identity named by ssl_client_cert and ssl_client_key. */
Identity client_identity(const craft::SslConfig& config)
{
  using craft::SslContextError;
  return Identity { craft::resolve_client_cert_and_key(config),
    config.client_cert_file.empty() ? "ssl_client_key" : "ssl_client_cert",
    config.client_key_file.empty() ? "ssl_client_cert" : "ssl_client_key",
    SslContextError::client_cert_file_unreadable,
    SslContextError::client_cert_file_not_a_certificate,
    SslContextError::client_key_file_unreadable,
    SslContextError::client_key_file_not_a_key,
    SslContextError::client_private_key_mismatch,
    SslContextError::own_client_certificate_rejected };
}

/** A certificate as it is presented: the leaf, and the chain sent after it. */
struct Presented {
  X509Ptr cert;
  X509StackPtr chain;
};

/** Read what @p id names, and check that the key goes with the certificate. */
craft::SslContextError read_identity(const Identity& id, Presented& out) noexcept
{
  using craft::log_error;
  using craft::SslContextError;

  const craft::CertAndKey& files = id.files;
  const BioPtr cert_bio { BIO_new_file(files.cert_file.c_str(), "r") };
  if (!cert_bio) {
    log_error() << id.cert_option << " '" << files.cert_file
                << "' cannot be read.";
    return id.cert_unreadable;
  }

  out.cert.reset(PEM_read_bio_X509(cert_bio.get(), nullptr, nullptr, nullptr));
  if (!out.cert) {
    log_error() << id.cert_option << " '" << files.cert_file
                << "' holds no certificate.";
    return id.not_a_certificate;
  }

  /* The rest is the chain this node presents. A peer validates against it. */
  out.chain.reset(sk_X509_new_null());
  if (!out.chain) {
    log_error() << "The TLS library could not allocate a certificate chain "
                   "to check the configuration against.";
    return SslContextError::context_allocation_failed;
  }
  while (X509* const extra
         = PEM_read_bio_X509(cert_bio.get(), nullptr, nullptr, nullptr)) {
    if (!sk_X509_push(out.chain.get(), extra)) {
      X509_free(extra);
      log_error() << "The TLS library could not allocate a certificate "
                     "chain to check the configuration against.";
      return SslContextError::context_allocation_failed;
    }
  }
  // The read that ends the loop queues an end-of-file error. It is not one.
  ERR_clear_error();

  /* Reopen from the start: the key can share the certificate's file, on
     either side of it. */
  const BioPtr key_bio { BIO_new_file(files.key_file.c_str(), "r") };
  if (!key_bio) {
    log_error() << id.key_option << " '" << files.key_file
                << "' cannot be read.";
    return id.key_unreadable;
  }

  const PkeyPtr key { PEM_read_bio_PrivateKey(
    key_bio.get(), nullptr, no_passphrase, nullptr) };
  if (!key) {
    log_error() << id.key_option << " '" << files.key_file
                << "' holds no private key this node can read. "
                   "Passphrase-protected keys are not supported.";
    return id.not_a_key;
  }

  if (X509_check_private_key(out.cert.get(), key.get()) != 1) {
    log_error() << "The private key in " << id.key_option << " '"
                << files.key_file << "' does not match the certificate in "
                << id.cert_option << " '" << files.cert_file
                << "'.";
    return id.mismatch;
  }
  return SslContextError::none;
}

/** Validate @p presented against @p store as a peer would, in the role it is
 * presented in: a TLS server when @p as_server, a TLS client otherwise, and
 * with the chain depth limit @p depth the handshake applies.
 *
 * @p alternative names what to configure instead when the certificate is not
 * permitted in that role, or is null when there is nothing to suggest. */
craft::SslContextError verify_identity(X509_STORE* store, const Identity& id,
  const Presented& presented, bool as_server, int depth,
  const char* alternative) noexcept
{
  using craft::log_error;
  using craft::SslContextError;

  const StoreCtxPtr store_ctx { X509_STORE_CTX_new() };
  if (!store_ctx
    || X509_STORE_CTX_init(store_ctx.get(), store, presented.cert.get(),
         presented.chain.get())
      != 1) {
    log_error() << "The TLS library could not set up a verification context "
                   "to check the configuration against.";
    return SslContextError::context_allocation_failed;
  }
  X509_STORE_CTX_set_depth(store_ctx.get(), depth);

#ifndef WOLFSSL_VERSION
  /* The purpose the handshake applies to a peer in this role, which checks
     the extended key usage against it. */
  if (X509_STORE_CTX_set_purpose(store_ctx.get(),
        as_server ? X509_PURPOSE_SSL_SERVER : X509_PURPOSE_SSL_CLIENT)
    != 1) {
    log_error() << "The TLS library could not set up a verification context "
                   "to check the configuration against.";
    return SslContextError::context_allocation_failed;
  }
#endif

  const char* const role = as_server ? "accepts" : "initiates";
  if (X509_verify_cert(store_ctx.get()) != 1) {
    const int reason = X509_STORE_CTX_get_error(store_ctx.get());
    log_error log;
    log << "This node's own certificate for connections it " << role << ", "
        << id.cert_option << " '" << id.files.cert_file
        << "', does not pass the validation this node applies to a peer: "
        << X509_verify_cert_error_string(reason) << " (code " << reason
        << "). Peers under TLS mode 'verify_ca' will refuse this node.";
    if (reason == X509_V_ERR_INVALID_PURPOSE) {
      log << " A certificate for connections this node " << role
          << " must permit TLS "
          << (as_server ? "server authentication (serverAuth)"
                        : "client authentication (clientAuth)")
          << " in its extended key usage";
      if (alternative) {
        log << ", or " << alternative;
      }
      log << '.';
    }
    return id.rejected;
  }

  if (ssl_verbose_logging() > 0) {
    craft::log_info() << "TLS mode 'verify_ca': this node's own certificate "
                         "for connections it "
                      << role << " validates against the configured CA.";
  }
  return SslContextError::none;
}

/** Load the configured CA and revocation material into @p store.
 *
 * Like craft::apply_ca_and_crl(), but with no SSL_CTX.
 */
craft::SslContextError load_verification_material(
  X509_STORE* store, const craft::SslConfig& config) noexcept
{
  if (!config.ca_file.empty() || !config.ca_path.empty()) {
    if (X509_STORE_load_locations(store,
          config.ca_file.empty() ? nullptr : config.ca_file.c_str(),
          config.ca_path.empty() ? nullptr : config.ca_path.c_str())
      != 1) {
      craft::log_error()
        << "The CA material configured as ssl_ca '" << config.ca_file
        << "' and ssl_ca_path '" << config.ca_path
        << "' cannot be loaded.";
      return craft::SslContextError::ca_unusable;
    }
  }

  if (config.crl_file.empty() && config.crl_path.empty()) {
    return craft::SslContextError::none;
  }

  if (X509_STORE_load_locations(store,
        config.crl_file.empty() ? nullptr : config.crl_file.c_str(),
        config.crl_path.empty() ? nullptr : config.crl_path.c_str())
    != 1) {
    craft::log_error()
      << "The revocation material configured as ssl_crl '" << config.crl_file
      << "' and ssl_crl_path '" << config.crl_path
      << "' cannot be loaded.";
    return craft::SslContextError::crl_unusable;
  }

  /* CRL_CHECK_ALL checks every certificate in the chain. A missing or stale
     list fails validation. */
  if (X509_STORE_set_flags(
        store, X509_V_FLAG_CRL_CHECK | X509_V_FLAG_CRL_CHECK_ALL)
    != 1) {
    craft::log_error()
      << "Revocation checking could not be enabled, so the lists configured "
         "as ssl_crl and ssl_crl_path would not be consulted.";
    return craft::SslContextError::crl_checking_not_enabled;
  }
  return craft::SslContextError::none;
}

/** Peer certificate verification callback for verify_ca.
 *
 * Logs the library's verdict and returns it unchanged.
 */
int verify_peer_callback(int preverify_ok, X509_STORE_CTX* ctx)
{
  X509* cert = X509_STORE_CTX_get_current_cert(ctx);
  int depth = X509_STORE_CTX_get_error_depth(ctx);
  int err = X509_STORE_CTX_get_error(ctx);

  if (ssl_verbose_logging() > 0) {
    craft::log_info() << "SSL certificate verification at depth " << depth
                      << ": " << (preverify_ok ? "PASSED" : "FAILED");

    if (!preverify_ok) {
      craft::log_warn() << "SSL verification error: "
                        << X509_verify_cert_error_string(err)
                        << " (code: " << err << ")";
    }

    log_certificate_details(cert, "peer");
  }

  if (!preverify_ok) {
    craft::log_warn() << "SSL certificate verification failed: "
                      << X509_verify_cert_error_string(err) << " at depth "
                      << depth;
  } else if (ssl_verbose_logging() > 0) {
    craft::log_info() << "SSL certificate verification passed at depth "
                      << depth;
  }

  return preverify_ok;
}

/* ----------------------------------------------------------------------
 * Protocol version policy.
 * ------------------------------------------------------------------- */

/** The protocol version range to negotiate, and the versions inside it not
 * to offer.
 *
 * OpenSSL expresses a contiguous range, so a set with a gap in it -
 * TLSv1.1 and TLSv1.3 but not TLSv1.2 - needs the gap disabled separately. */
struct TlsVersionPolicy {
  int min_version;
  int max_version;
  // SSL_OP_NO_* for versions inside the range. Unsigned to match the
  // SSL_OP_* macros, which OpenSSL 3 defines as uint64_t.
  uint64_t disabled_options;
};

struct TlsVersionName {
  const char* name;
  int version;
  uint64_t no_option;
};

constexpr TlsVersionName tls_version_names[] = {
  { "TLSv1.0", TLS1_VERSION,   SSL_OP_NO_TLSv1 },
  { "TLSv1.1", TLS1_1_VERSION, SSL_OP_NO_TLSv1_1 },
  { "TLSv1.2", TLS1_2_VERSION, SSL_OP_NO_TLSv1_2 },
#ifdef TLS1_3_VERSION
  { "TLSv1.3", TLS1_3_VERSION, SSL_OP_NO_TLSv1_3 },
#endif
};

bool tls_version_name_equals(
  std::string_view name, std::string_view known) noexcept
{
  return std::equal(name.begin(), name.end(), known.begin(), known.end(),
    [](unsigned char a, unsigned char b) {
      return std::tolower(a) == std::tolower(b);
    });
}

std::string_view trim(std::string_view s) noexcept
{
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
    s.remove_prefix(1);
  }
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
    s.remove_suffix(1);
  }
  return s;
}

/** The index into tls_version_names of the entry @p name refers to, or
 * std::string_view::npos if it refers to none.
 *
 * Canonical names only. TLSv1.0 and TLSv1.1 are among them so that naming one
 * is answered with what is wrong with it rather than with "unknown". */
size_t find_tls_version(std::string_view name) noexcept
{
  for (size_t i = 0; i < std::size(tls_version_names); ++i) {
    if (tls_version_name_equals(name, tls_version_names[i].name)) {
      return i;
    }
  }
  return std::string_view::npos;
}

/** The lowest version this node negotiates, whatever tls_version asks for.
 *
 * TLS 1.0 and TLS 1.1 are the first two entries unconditionally, so the floor
 * is the third. */
constexpr size_t tls_floor_index = 2;
static_assert(tls_version_names[tls_floor_index].version == TLS1_2_VERSION,
  "tls_floor_index must name the TLSv1.2 entry");

/** Parse a comma separated list of protocol version names, and hold the
 * result to the TLS 1.2 floor.
 *
 * Versions below the floor are dropped with a warning. A list with nothing
 * above the floor is refused.
 *
 * Returns the reason, having logged it, when the list cannot be applied. */
craft::SslContextError parse_tls_versions(
  std::string_view versions, TlsVersionPolicy& policy) noexcept
{
  bool selected[std::size(tls_version_names)] = {};
  bool any = false;

  size_t pos = 0;
  while (pos <= versions.size()) {
    const size_t comma = versions.find(',', pos);
    const std::string_view name = trim(versions.substr(pos,
      comma == std::string_view::npos ? std::string_view::npos : comma - pos));
    if (!name.empty()) {
      const size_t i = find_tls_version(name);
      if (i == std::string_view::npos) {
        craft::log_error() << "Unknown TLS version '" << name
                           << "' in tls_version";
        return craft::SslContextError::tls_version_unrecognised;
      }
      selected[i] = true;
      any = true;
    }
    if (comma == std::string_view::npos) {
      break;
    }
    pos = comma + 1;
  }

  if (!any) {
    craft::log_error() << "tls_version selects no protocol version";
    return craft::SslContextError::tls_version_unrecognised;
  }

  std::string below_floor;
  for (size_t i = 0; i < tls_floor_index; ++i) {
    if (selected[i]) {
      if (!below_floor.empty()) {
        below_floor += ',';
      }
      below_floor += tls_version_names[i].name;
      selected[i] = false;
    }
  }

  if (!below_floor.empty()) {
    bool remains = false;
    for (size_t i = tls_floor_index; i < std::size(selected); ++i) {
      remains = remains || selected[i];
    }
    if (!remains) {
      craft::log_error() << "tls_version '" << versions << "' selects only "
                         << below_floor
                         << ", which this node does not negotiate. TLSv1.2 is "
                            "the lowest version available.";
      return craft::SslContextError::tls_version_below_floor;
    }
    craft::log_warn() << "tls_version '" << versions << "' names "
                      << below_floor
                      << ", which this node does not negotiate. Only the "
                         "remaining versions are offered.";
  }

  size_t lowest = 0;
  while (!selected[lowest]) {
    ++lowest;
  }
  size_t highest = std::size(tls_version_names) - 1;
  while (!selected[highest]) {
    --highest;
  }

  policy.min_version = tls_version_names[lowest].version;
  policy.max_version = tls_version_names[highest].version;
  policy.disabled_options = 0;
  for (size_t i = lowest + 1; i < highest; ++i) {
    if (!selected[i]) {
      policy.disabled_options |= tls_version_names[i].no_option;
    }
  }
  return craft::SslContextError::none;
}

/* ----------------------------------------------------------------------
 * Cipher policy.
 * ------------------------------------------------------------------- */

/** Default TLS 1.2 and below cipher policy: forward secret AEAD suites
 * only. */
const char* const default_cipher_list =
  "ECDHE-ECDSA-AES256-GCM-SHA384:"
  "ECDHE-RSA-AES256-GCM-SHA384:"
  "ECDHE-ECDSA-CHACHA20-POLY1305:"
  "ECDHE-RSA-CHACHA20-POLY1305:"
  "ECDHE-ECDSA-AES128-GCM-SHA256:"
  "ECDHE-RSA-AES128-GCM-SHA256:"
  "DHE-RSA-AES256-GCM-SHA384:"
  "DHE-RSA-CHACHA20-POLY1305:"
  "DHE-RSA-AES128-GCM-SHA256";

/** Default TLS 1.3 ciphersuite policy, stated so that it does not change with
 * the linked TLS library. */
const char* const default_ciphersuites =
  "TLS_AES_256_GCM_SHA384:"
  "TLS_CHACHA20_POLY1305_SHA256:"
  "TLS_AES_128_GCM_SHA256";

craft::CertAndKey resolve_pair(
  const std::string& cert_option, const std::string& key_option) noexcept
{
  const std::string& cert_file = cert_option.empty() ? key_option : cert_option;
  const std::string& key_file = key_option.empty() ? cert_option : key_option;
  return craft::CertAndKey { cert_file, key_file, !cert_file.empty() };
}

} // anonymous namespace

craft::CertAndKey craft::resolve_cert_and_key(const SslConfig& config) noexcept
{
  return resolve_pair(config.cert_file, config.key_file);
}

craft::CertAndKey craft::resolve_client_cert_and_key(
  const SslConfig& config) noexcept
{
  return has_client_cert_and_key(config)
    ? resolve_pair(config.client_cert_file, config.client_key_file)
    : resolve_cert_and_key(config);
}

/** See ssl_context.hpp. */
craft::SslContextError craft::validate_ssl_config(
  const SslConfig& config, TlsMode mode) noexcept
{
  const Identity server = server_identity(config);
  const bool separate_client = has_client_cert_and_key(config);
  const Identity client = separate_client ? client_identity(config) : server;

  Presented server_presented;
  if (server.files.configured) {
    if (const SslContextError error = read_identity(server, server_presented);
      error != SslContextError::none) {
      return error;
    }
  }
  Presented client_presented;
  if (separate_client) {
    if (const SslContextError error = read_identity(client, client_presented);
      error != SslContextError::none) {
      return error;
    }
  }

  /* Checked before the store is built, so that the message names what is
     missing. */
  if (mode == TlsMode::verify_ca) {
    if (config.ca_file.empty() && config.ca_path.empty()) {
      log_error()
        << "TLS mode 'verify_ca' validates the peer certificate against a CA, "
           "but neither ssl_ca nor ssl_ca_path is configured.";
      return SslContextError::verify_ca_without_ca;
    }
    /* Each node accepts and initiates connections, so it needs a certificate.
       One option is enough, because one file can hold both. */
    if (!server.files.configured) {
      log_error()
        << "TLS mode 'verify_ca' requires a certificate on both ends of every "
           "connection, but this node has none to present. Configure ssl_cert "
           "and ssl_key, or either one alone if that file holds both.";
      return SslContextError::verify_ca_without_certificate;
    }
  }

  /* A path that was configured is meant to be used, whether or not the mode
     consults it, so the store is loaded under every mode. */
  const StorePtr store { X509_STORE_new() };
  if (!store) {
    log_error() << "The TLS library could not allocate a certificate store to "
                   "check the configuration against.";
    return SslContextError::context_allocation_failed;
  }

  if (const SslContextError error
      = load_verification_material(store.get(), config);
    error != SslContextError::none) {
    return error;
  }

  if (mode != TlsMode::verify_ca) {
    return SslContextError::none;
  }

  /* Validate our own certificates for each role, as a handshake would. */
  if (const SslContextError error = verify_identity(store.get(), server,
        server_presented, true, config.verify_depth, nullptr);
    error != SslContextError::none) {
    return error;
  }
  return verify_identity(store.get(), client,
    separate_client ? client_presented : server_presented, false,
    config.verify_depth,
    separate_client ? nullptr
                    : "ssl_client_cert and ssl_client_key must name a "
                      "certificate and key for that role");
}

/** See ssl_context.hpp. The versions negotiated, and the features never
 * offered. */
craft::SslContextError craft::apply_tls_version_policy(
  SSL_CTX* ctx, const SslConfig& config) noexcept
{
  // An unset option is the whole range the floor allows.
  TlsVersionPolicy versions { TLS1_2_VERSION,
#ifdef TLS1_3_VERSION
    TLS1_3_VERSION,
#else
    TLS1_2_VERSION,
#endif
    0 };
  if (!config.tls_versions.empty()) {
    const SslContextError error
      = parse_tls_versions(config.tls_versions, versions);
    if (error != SslContextError::none) {
      return error;
    }
  }
  assert(versions.min_version >= TLS1_2_VERSION);

  if (SSL_CTX_set_min_proto_version(ctx, versions.min_version) != 1) {
    log_error() << "Failed to set minimum TLS version";
    return SslContextError::tls_version_not_applied;
  }
  if (SSL_CTX_set_max_proto_version(ctx, versions.max_version) != 1) {
    log_error() << "Failed to set maximum TLS version";
    return SslContextError::tls_version_not_applied;
  }

  // Renegotiation and compression are never offered.
  uint64_t ssl_options = SSL_OP_NO_COMPRESSION | versions.disabled_options;
#ifdef SSL_OP_NO_RENEGOTIATION
  ssl_options |= SSL_OP_NO_RENEGOTIATION;
#endif
#ifdef WOLFSSL_VERSION
  // wolfSSL takes the options as a signed long.
  SSL_CTX_set_options(ctx, static_cast<long>(ssl_options));
#else
  SSL_CTX_set_options(ctx, ssl_options);
#endif

  return SslContextError::none;
}

/** See ssl_context.hpp. The suites negotiated. */
craft::SslContextError craft::apply_cipher_policy(
  SSL_CTX* ctx, const SslConfig& config) noexcept
{
  const bool cipher_list_configured = !config.cipher_list.empty();
  std::string cipher_list = cipher_list_configured
    ? config.cipher_list
    : std::string(default_cipher_list);

#ifdef TLS1_3_VERSION
  const std::string ciphersuites = config.ciphersuites.empty()
    ? std::string(default_ciphersuites)
    : config.ciphersuites;

#ifdef WOLFSSL_VERSION
  /* wolfSSL defines SSL_CTX_set_ciphersuites as SSL_CTX_set_cipher_list, so
     a second call replaces the list the first one set rather than adding to
     it, which would leave nothing to negotiate below TLS 1.3. Its list parser
     matches the IANA TLS 1.3 names as well as its own, so both policies go in
     as one list. */
  cipher_list += ':';
  cipher_list += ciphersuites;
#endif
#else
  /* Without TLS 1.3 the option cannot be applied, so refuse it. */
  if (!config.ciphersuites.empty()) {
    log_error() << "ssl_ciphersuites names TLS 1.3 suites, which this build "
                   "cannot negotiate";
    return SslContextError::ciphersuites_not_supported;
  }
#endif

  if (ssl_verbose_logging() > 0) {
    log_info() << "SSL context: Setting cipher list"
               << (cipher_list_configured ? ": " : " (default): ")
               << cipher_list;
  }
  if (SSL_CTX_set_cipher_list(ctx, cipher_list.c_str()) <= 0) {
    log_error() << "Failed to set cipher list '" << cipher_list
                << "': it selects no cipher this TLS library supports";
    return SslContextError::cipher_list_not_supported;
  }

#if defined(TLS1_3_VERSION) && !defined(WOLFSSL_VERSION)
  if (ssl_verbose_logging() > 0) {
    log_info() << "SSL context: Setting TLS 1.3 ciphersuites"
               << (config.ciphersuites.empty() ? " (default): " : ": ")
               << ciphersuites;
  }
  if (SSL_CTX_set_ciphersuites(ctx, ciphersuites.c_str()) <= 0) {
    log_error() << "Failed to set TLS 1.3 ciphersuites '" << ciphersuites
                << "': they select no suite this TLS library supports";
    return SslContextError::ciphersuites_not_supported;
  }
#endif

  return SslContextError::none;
}

/** See ssl_context.hpp. What a peer certificate is validated against, and what withdraws
 * one that was valid. */
craft::SslContextError craft::apply_ca_and_crl(
  SSL_CTX* ctx, const SslConfig& config) noexcept
{
  if (!config.ca_file.empty() || !config.ca_path.empty()) {
    const char* ca_file
      = config.ca_file.empty() ? nullptr : config.ca_file.c_str();
    const char* ca_path
      = config.ca_path.empty() ? nullptr : config.ca_path.c_str();

    if (ssl_verbose_logging() > 0) {
      craft::log_info() << "SSL context: Loading CA certificates from "
                        << (ca_file ? ca_file : "(none)") << " and "
                        << (ca_path ? ca_path : "(none)");
    }

    if (SSL_CTX_load_verify_locations(ctx, ca_file, ca_path) <= 0) {
      craft::log_error() << "Failed to load CA certificates";
      return craft::SslContextError::ca_load_failed;
    }

    if (ssl_verbose_logging() > 0) {
      craft::log_info() << "SSL context: CA certificates loaded successfully";
    }
  }

  // Revocation lists. Without these a certificate stays accepted until it
  // expires, however long ago it was withdrawn.
  if (config.crl_file.empty() && config.crl_path.empty()) {
    return craft::SslContextError::none;
  }

  const char* crl_file
    = config.crl_file.empty() ? nullptr : config.crl_file.c_str();
  const char* crl_path
    = config.crl_path.empty() ? nullptr : config.crl_path.c_str();

  if (ssl_verbose_logging() > 0) {
    craft::log_info() << "SSL context: Loading revocation lists from "
                      << (crl_file ? crl_file : "(none)") << " and "
                      << (crl_path ? crl_path : "(none)");
  }

  X509_STORE* store = SSL_CTX_get_cert_store(ctx);
  if (X509_STORE_load_locations(store, crl_file, crl_path) == 0) {
    craft::log_error() << "Failed to load revocation lists";
    return craft::SslContextError::crl_load_failed;
  }
  // CRL_CHECK_ALL checks every certificate in the chain. A missing list
  // fails verification.
  if (X509_STORE_set_flags(
        store, X509_V_FLAG_CRL_CHECK | X509_V_FLAG_CRL_CHECK_ALL)
    == 0) {
    craft::log_error() << "Failed to enable revocation checking";
    return craft::SslContextError::crl_checking_not_enabled;
  }

  if (ssl_verbose_logging() > 0) {
    craft::log_info() << "SSL context: Revocation lists loaded successfully";
  }
  return craft::SslContextError::none;
}

/** See ssl_context.hpp. How strictly the peer is checked. This is where the difference
 * between the modes lives; nothing here can fail. */
void craft::apply_peer_verification(
  SSL_CTX* ctx, const SslConfig& config, TlsMode mode) noexcept
{
  if (mode == craft::TlsMode::verify_ca) {
    SSL_CTX_set_verify(ctx,
      SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
      verify_peer_callback);
    if (ssl_verbose_logging() > 0) {
      craft::log_info()
        << "SSL context: Using strict certificate verification callback";
    }
  } else {
    // encrypt validates nothing, so it asks for nothing. disabled does not
    // reach here at all: it builds no SSL context.
    SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);
    if (ssl_verbose_logging() > 0) {
      craft::log_info() << "SSL context: No peer certificate verification";
    }
  }
  SSL_CTX_set_verify_depth(ctx, config.verify_depth);
}
