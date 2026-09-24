/* Copyright (c) 2025,2026 MariaDB Corporation.

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "raft_tls_stream.h"

#include "my_global.h"
#include "violite.h"

#ifdef HAVE_OPENSSL
#include "ssl_compat.h"
#endif /* HAVE_OPENSSL */
#include <openssl/ssl.h>
#include <openssl/pem.h>

#include "raft_logger.h"
#include "raft_service.h"

#include "craft/mutable_buffer.hpp"
#include "craft/ssl_context.hpp"
#include "craft/tcp_stream.hpp"

#include <openssl/x509v3.h>
#include <openssl/err.h>

#include <mutex>

unsigned long int raft_tls_mode;
char *raft_ssl_key;
char *raft_ssl_cert;
char *raft_ssl_client_key;
char *raft_ssl_client_cert;
char *raft_ssl_ca;
char *raft_ssl_capath;
char *raft_ssl_cipher;
char *raft_ssl_crl;
char *raft_ssl_crlpath;
unsigned long long raft_tls_version;
char *raft_ssl_ciphersuites;
unsigned int raft_ssl_verify_depth;
unsigned int raft_ssl_verbose;

/* Indexed by raft_tls_mode, in the order of raft_tls_mode_names in raft.cc. */
static const craft::TlsMode raft_tls_modes[]=
{
  craft::TlsMode::disabled,
  craft::TlsMode::encrypt,
  craft::TlsMode::verify_ca,
};

craft::TlsMode raft_resolve_tls_mode() noexcept
{
  return raft_tls_modes[raft_tls_mode];
}

void raft_log_tls_mode() noexcept
{
  const craft::TlsMode mode= raft_resolve_tls_mode();
  const char *name= craft::tls_mode_to_string(mode);

  raft::log_info() << "Raft TLS mode: " << name;

  if (mode == craft::TlsMode::disabled)
  {
    raft::log_warn() << "Raft TLS mode 'disabled': cluster connections are "
                        "plaintext and the peer is not authenticated. Set "
                        "raft_tls_mode=VERIFY_CA to encrypt them and "
                        "validate the peer.";
  }
  else if (mode == craft::TlsMode::encrypt)
  {
    raft::log_warn() << "Raft TLS mode 'encrypt' does not authenticate the "
                        "peer: an active man-in-the-middle is not excluded. "
                        "Set raft_tls_mode=VERIFY_CA to validate the peer.";
  }
}

/** An option left unset arrives as NULL, one cleared as the empty string. */
static bool raft_tls_option_unset(const char *value) noexcept
{
  return value == nullptr || *value == '\0';
}

static void raft_tls_set_option(std::string &field, const char *value)
{
  if (!raft_tls_option_unset(value))
    field= value;
}

std::string raft_tls_version_list(unsigned long long tls_version)
{
  if (!tls_version)
    return "TLSv1.2,TLSv1.3";

  static const struct
  {
    unsigned long long bit;
    const char *name;
  } names[]= {
      {VIO_TLSv1_0, "TLSv1.0"},
      {VIO_TLSv1_1, "TLSv1.1"},
      {VIO_TLSv1_2, "TLSv1.2"},
      {VIO_TLSv1_3, "TLSv1.3"},
  };

  std::string result;
  for (const auto &v : names)
  {
    if (tls_version & v.bit)
    {
      if (!result.empty())
        result+= ',';
      result+= v.name;
    }
  }
  return result;
}

craft::SslConfig raft_craft_ssl_config()
{
  craft::SslConfig config;
  config.tls_mode= raft_resolve_tls_mode();
  raft_tls_set_option(config.cert_file, raft_ssl_cert);
  raft_tls_set_option(config.key_file, raft_ssl_key);
  raft_tls_set_option(config.client_cert_file, raft_ssl_client_cert);
  raft_tls_set_option(config.client_key_file, raft_ssl_client_key);
  raft_tls_set_option(config.ca_file, raft_ssl_ca);
  raft_tls_set_option(config.ca_path, raft_ssl_capath);
  raft_tls_set_option(config.crl_file, raft_ssl_crl);
  raft_tls_set_option(config.crl_path, raft_ssl_crlpath);
  raft_tls_set_option(config.cipher_list, raft_ssl_cipher);
  raft_tls_set_option(config.ciphersuites, raft_ssl_ciphersuites);
  config.tls_versions= raft_tls_version_list(raft_tls_version);
  config.verify_depth= static_cast<int>(
      std::min<unsigned int>(raft_ssl_verify_depth, INT_MAX));
  config.verbose_logging= raft_ssl_verbose;
  return config;
}

/** Does this file hold a PEM private key? One file may hold a certificate
    and its key, so the option that names a file does not say this. */
static bool raft_tls_holds_private_key(const char *path) noexcept
{
  FILE *f= fopen(path, "r");

  if (!f)
    return false;

  /* Every PEM private key header ends so: "-----BEGIN PRIVATE KEY-----",
     "-----BEGIN RSA PRIVATE KEY-----" and so on. */
  char line[512];
  bool found= false;

  while (!found && fgets(line, sizeof(line), f))
    found= strstr(line, "PRIVATE KEY-----") != nullptr;
  fclose(f);
  return found;
}

/** Refuse a private key that any account may rewrite: whoever rewrites it
  chooses the identity this node presents. Warn when another account may
  read it. Only a warning, because git does not record permissions, so key
  material often arrives group readable or writable.

  @return false, having logged the option and the file mode, if the file
  holds a key that any account may write. */
static bool raft_tls_key_is_protected(const char *path,
                                      const char *option) noexcept
{
  struct stat st;

  if (stat(path, &st) != 0 || !(st.st_mode & (S_IRWXG | S_IRWXO)) ||
      !raft_tls_holds_private_key(path))
    return true;

  const unsigned mode= (unsigned) (st.st_mode & 07777);

  if (st.st_mode & S_IWOTH)
  {
    raft::log_error() << option << "='" << path << "' holds a private key "
                         "that any account may rewrite (mode 0"
                      << std::oct << mode << std::dec << ").";
    return false;
  }

  raft::log_warn() << option << "='" << path << "' holds a private key "
                      "that another account may read (mode 0"
                   << std::oct << mode << std::dec << ").";
  return true;
}

/* The TLS values go into the raft server process parameters, a line of
   space separated key=value pairs, and into the state transfer command,
   which a shell runs. Neither can quote a value, so each value may hold
   only characters both read as data. The ranges are spelled out because
   isalnum() depends on the locale. */
static bool raft_tls_alnum(const unsigned char c)
{
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
         (c >= 'A' && c <= 'Z');
}

static bool raft_tls_path_char(const unsigned char c)
{
  return raft_tls_alnum(c) || c == '-' || c == '_' || c == '.' || c == '/';
}

/** OpenSSL cipher list syntax needs more punctuation than a path. */
static bool raft_tls_cipher_char(const unsigned char c)
{
  return raft_tls_path_char(c) || c == ':' || c == '+' || c == '!' ||
         c == '@' || c == '=' || c == ',';
}

typedef bool (*raft_tls_char_pred)(const unsigned char);

static bool raft_tls_value_is_safe(const char *value, const char *option,
                                   raft_tls_char_pred allowed) noexcept
{
  if (raft_tls_option_unset(value))
    return true;

  for (size_t i= 0; value[i] != '\0'; i++)
  {
    const unsigned char c= (unsigned char) value[i];

    if (!allowed(c))
    {
      /* A number, not the character: a log line must not carry it. */
      raft::log_error() << option << " holds an illegal character at "
                           "position " << i << ": 0x" << std::hex
                        << (unsigned) c << std::dec << ". The value is "
                           "passed to the raft server process and to the "
                           "state transfer, which cannot quote it.";
      return false;
    }
  }
  return true;
}

static bool raft_tls_values_are_safe() noexcept
{
  const struct
  {
    const char *value;
    const char *option;
    raft_tls_char_pred allowed;
  } values[]= {
      {raft_ssl_key, "raft_ssl_key", raft_tls_path_char},
      {raft_ssl_cert, "raft_ssl_cert", raft_tls_path_char},
      {raft_ssl_client_key, "raft_ssl_client_key", raft_tls_path_char},
      {raft_ssl_client_cert, "raft_ssl_client_cert", raft_tls_path_char},
      {raft_ssl_ca, "raft_ssl_ca", raft_tls_path_char},
      {raft_ssl_capath, "raft_ssl_capath", raft_tls_path_char},
      {raft_ssl_crl, "raft_ssl_crl", raft_tls_path_char},
      {raft_ssl_crlpath, "raft_ssl_crlpath", raft_tls_path_char},
      {raft_ssl_cipher, "raft_ssl_cipher", raft_tls_cipher_char},
      {raft_ssl_ciphersuites, "raft_ssl_ciphersuites", raft_tls_cipher_char},
  };

  for (const auto &v : values)
  {
    if (!raft_tls_value_is_safe(v.value, v.option, v.allowed))
      return false;
  }
  return true;
}

bool raft_check_tls_config() noexcept
try
{
  craft::set_ssl_verbose_logging(raft_ssl_verbose);

  /* Before the mode: the values are passed on whatever the mode. */
  if (!raft_tls_values_are_safe())
    return false;

  const craft::TlsMode mode= raft_resolve_tls_mode();

  if (mode == craft::TlsMode::disabled)
    return true;

#ifdef HAVE_WOLFSSL
  /* vio refuses revocation lists when built with wolfSSL. */
  if (!raft_tls_option_unset(raft_ssl_crl) ||
      !raft_tls_option_unset(raft_ssl_crlpath))
  {
    raft::log_error() << "raft_ssl_crl and raft_ssl_crlpath are not supported "
                         "in a server built with wolfSSL. Unset them, or use "
                         "a server built with OpenSSL.";
    return false;
  }
#endif

  /* craft names the option at fault. It cannot say what vio does when
     the material is absent. */
  switch (craft::validate_ssl_config(raft_craft_ssl_config(), mode))
  {
  case craft::SslContextError::none:
    break;
  case craft::SslContextError::verify_ca_without_ca:
    raft::log_error() << "Configure raft_ssl_ca or raft_ssl_capath. Without "
                         "a CA, vio falls back to the system certificate "
                         "store, so a peer presenting any publicly signed "
                         "certificate would pass.";
    return false;
  case craft::SslContextError::verify_ca_without_certificate:
    raft::log_error() << "Configure raft_ssl_cert and raft_ssl_key, or "
                         "either one alone if that file holds both. Without "
                         "them, vio generates a self-signed certificate for "
                         "accepted connections and presents none on "
                         "initiated ones, so every peer refuses this node.";
    return false;
  default:
    return false;
  }

  /* validate_ssl_config() does not read the version and cipher options.
     Apply them to a context of their own so a bad value refuses the start. */
  {
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx{
        SSL_CTX_new(TLS_method()), SSL_CTX_free};
    const craft::SslConfig config= raft_craft_ssl_config();

    if (!ctx ||
        craft::apply_tls_version_policy(ctx.get(), config) !=
            craft::SslContextError::none ||
        craft::apply_cipher_policy(ctx.get(), config) !=
            craft::SslContextError::none)
      return false;
  }

  const struct
  {
    const char *value;
    const char *option;
  } files[]= {
      {raft_ssl_key, "raft_ssl_key"},
      {raft_ssl_cert, "raft_ssl_cert"},
      {raft_ssl_client_key, "raft_ssl_client_key"},
      {raft_ssl_client_cert, "raft_ssl_client_cert"},
  };

  for (const auto &f : files)
  {
    if (!raft_tls_option_unset(f.value) &&
        !raft_tls_key_is_protected(f.value, f.option))
      return false;
  }
  return true;
}
catch (const std::exception &e)
{
  raft::log_error() << "Could not check the raft TLS configuration: "
                    << e.what();
  return false;
}

/*
  Raft_tls_stream
*/

namespace {
struct Raft_vio_ssl_deleter
{
  void operator()(void *ptr) {
    /* Also called for the null pointer of a failed vio call. */
    if (!ptr)
      return;
    struct st_VioSSLFd* fd = static_cast<struct st_VioSSLFd*>(ptr);
    SSL_CTX_free(fd->ssl_context);
    my_free(fd);
  }
};

/** The acceptor TLS context, read per accepted connection. A reload
  replaces it. Connections keep the context they were built with, so a
  replaced one is freed when the last of them closes. vio bundles the
  context with its paths in st_VioSSLFd, so craft::SslContextHolder, which
  holds a bare SSL_CTX, does not fit. */
class Raft_vio_ssl_holder
{
public:
  std::shared_ptr<struct st_VioSSLFd> get() const
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_fd;
  }

  void set(std::shared_ptr<struct st_VioSSLFd> fd)
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_fd.swap(fd);
  }

private:
  mutable std::mutex m_mutex;
  std::shared_ptr<struct st_VioSSLFd> m_fd;
};

Raft_vio_ssl_holder acceptor_ssl;
}
struct Raft_tls_stream::Impl
{
  MYSQL_SOCKET socket{};
  std::shared_ptr<struct st_VioSSLFd> vio_ssl{};
  SSL *ssl{};
  static constexpr size_t write_buf_capacity= 1llu << 18;
  craft::Buffer write_buf;
  Impl()
  {
    socket= mysql_socket_invalid();
    write_buf.reserve(write_buf_capacity);
  }

  ~Impl()
  {
    if (ssl)
    {
      SSL_free(ssl);
    }
    vio_ssl.reset();
    if (mysql_socket_getfd(socket) != INVALID_SOCKET)
    {
      /* Also releases the PSI socket instrumentation registered in
         register_socket(): mysql_socket_close() calls destroy_socket()
         on socket.m_psi. */
      mysql_socket_close(socket);
    }
  }
  /* Attempt to release excess memory */
  void trim_write_buf()
  {
    write_buf.clear();
    if (write_buf.capacity() > write_buf_capacity) {
      write_buf.reserve(write_buf_capacity);
      write_buf.shrink_to_fit();
    }
  }
};

static std::string to_string(const std::optional<craft::Address> &addr)
{
  return addr ? addr->to_string() : "undefined";
}

Raft_tls_stream::Raft_tls_stream(std::unique_ptr<Impl> impl,
                                 const std::optional<craft::Address>& remote_addr)
    : m_impl{std::move(impl)}
{
  register_socket();
  record_endpoint_addresses(remote_addr);
  RAFT_LOG_DEBUG_F("raft_tls_stream")
      << " Created TLS connection " << log_id();
}

Raft_tls_stream::~Raft_tls_stream() {
  RAFT_LOG_DEBUG_F("raft_tls_stream")
      << " Destroyed TLS connection " << log_id();
}

#ifdef HAVE_PSI_SOCKET_INTERFACE
extern PSI_socket_key get_raft_socket_key(void);
#endif

void Raft_tls_stream::register_socket() noexcept
{
#ifdef HAVE_PSI_SOCKET_INTERFACE
  struct sockaddr_storage addr;
  socklen_t addr_len= sizeof(addr);
  ::memset(&addr, 0, addr_len);
  if (mysql_socket_getsockname(m_impl->socket, (struct sockaddr *) &addr,
                               &addr_len))
  {
    raft::log_warn() << "Could not get sockname " << ::strerror(errno);
  }
  else
  {
    m_impl->socket.m_psi= PSI_SOCKET_CALL(init_socket)(
        get_raft_socket_key(), (const my_socket *) &m_impl->socket.fd,
        (const struct sockaddr *) &addr, addr_len);
  }
#endif /* HAVE_PSI_SOCKET_INTERFACE */
}

static std::string print_x509_name(X509_NAME* name_obj)
{
  char buf[256] = {'\0'};
  if (X509_NAME_oneline(name_obj, buf, sizeof(buf)) == NULL) {
    RAFT_LOG_DEBUG_F("raft_tls_stream") << "Could not print name";
  }
  return buf;
}

/** vio reads an empty option as a file name. */
static const char *raft_tls_opt(const char *value) noexcept
{
  return raft_tls_option_unset(value) ? nullptr : value;
}

/** Apply the version, cipher and peer verification policy to a context
    vio built. vio applies no TLS version to a connector, never applies
    raft_ssl_ciphersuites, and leaves renegotiation and compression on. */
static bool raft_apply_ssl_policy(SSL_CTX *ctx) noexcept
try
{
  const craft::SslConfig config= raft_craft_ssl_config();

  if (craft::apply_tls_version_policy(ctx, config) !=
          craft::SslContextError::none ||
      craft::apply_cipher_policy(ctx, config) != craft::SslContextError::none)
    return false;
  craft::apply_peer_verification(ctx, config, raft_resolve_tls_mode());
  return true;
}
catch (const std::exception &e)
{
  raft::log_error() << "Could not apply the raft TLS policy: " << e.what();
  return false;
}

/** Build the acceptor context from the files as they are on disk. */
static std::shared_ptr<struct st_VioSSLFd> raft_make_acceptor_ssl() noexcept
{
  enum enum_ssl_init_error error= SSL_INITERR_NOERROR;
  std::shared_ptr<struct st_VioSSLFd> vio_ssl{
    new_VioSSLAcceptorFd(raft_tls_opt(raft_ssl_key), raft_tls_opt(raft_ssl_cert),
                         raft_tls_opt(raft_ssl_ca), raft_tls_opt(raft_ssl_capath),
                         raft_tls_opt(raft_ssl_cipher), &error,
                         raft_tls_opt(raft_ssl_crl),
                         raft_tls_opt(raft_ssl_crlpath), raft_tls_version,
                         nullptr),
    Raft_vio_ssl_deleter{}};
  if (!vio_ssl) {
    raft::log_error() << "Could not create VIO SSL for acceptor: " << error
                      << sslGetErrString(error);
    return {};
  }
  if (!raft_apply_ssl_policy(vio_ssl->ssl_context))
    return {};
  return vio_ssl;
}

static void print_ssl_status(SSL *ssl)
{
  X509 *cert= SSL_get_peer_certificate(ssl);
  if (!cert)
  {
    RAFT_LOG_DEBUG_F("raft_tls_stream")
        << "server_handshake no peer certificate";
  }
  else
  {
    RAFT_LOG_DEBUG_F("raft_tls_stream")
        << "subject name " << print_x509_name(X509_get_subject_name(cert));
    X509_free(cert);
  }
  const char *cipher = SSL_get_cipher_name(ssl);
  if (!cipher) {
    RAFT_LOG_DEBUG_F("raft_tls_stream") << "no cipher";
  }
  else
  {
    RAFT_LOG_DEBUG_F("raft_tls_stream") << "cipher " << cipher;
  }
}

craft::ClusterIoStream::Status Raft_tls_stream::client_handshake() noexcept
{
  RAFT_LOG_DEBUG_F("raft_tls_stream") << "client_handshake";
  clear_error();
  const Status ret= ssl_op(SSL_connect(m_impl->ssl), "client_handshake");
  if (ret == Status::success)
  {
    RAFT_LOG_DEBUG_F("raft_tls_stream") << "client_handshake success";
    print_ssl_status(m_impl->ssl);
    notify_SSL_info();
    m_handshake_complete= true;
  }
  return ret;
}

craft::ClusterIoStream::Status Raft_tls_stream::server_handshake() noexcept
{
  RAFT_LOG_DEBUG_F("raft_tls_stream") << "server_handshake";
  clear_error();
  const Status ret= ssl_op(SSL_accept(m_impl->ssl), "server_handshake");
  if (ret == Status::success)
  {
    RAFT_LOG_DEBUG_F("raft_tls_stream") << "server_handshake success";
    print_ssl_status(m_impl->ssl);
    notify_SSL_info();
    m_handshake_complete= true;
  }
  return ret;
}

craft::ClusterIoStream::Result Raft_tls_stream::do_ssl_read(char *buf,
                                                           size_t len) noexcept
{
  size_t bytes_transferred= 0;
  int result= SSL_read(m_impl->ssl, buf, len);
  const Status status= ssl_op(result, "read");
  /* Wants another read, but there is already readable data. */
  if (status == Status::want_read &&
      (bytes_transferred= SSL_pending(m_impl->ssl)) > 0)
  {
    result= SSL_read(m_impl->ssl, buf, bytes_transferred);
    DBUG_ASSERT(result > 0 && size_t(result) == bytes_transferred);
    return {status, size_t(result)};
  }
  else if (result > 0)
  {
    bytes_transferred= result;
  }
  return {status, bytes_transferred};
}

craft::ClusterIoStream::Result
Raft_tls_stream::read(craft::MutableBuffer &buf) noexcept
{
  clear_error();
  return do_ssl_read(buf.data(), buf.size());
}

craft::ClusterIoStream::Result
Raft_tls_stream::read(craft::Streambuf &streambuf) noexcept
try
{
  clear_error();
  craft::MutableBuffersType buffers= streambuf.prepare(1llu << 16);
  char *buf= craft::buffer_cast<char *>(buffers);
  size_t len= craft::buffer_size(buffers);
  Result ret= do_ssl_read(buf, len);
  streambuf.commit(ret.bytes_transferred);
  return ret;
}
catch (...)
{
  m_last_error= craft::make_system_error_code(ENOMEM);
  return {Status::error, 0};
}

craft::ClusterIoStream::Result
Raft_tls_stream::do_ssl_write(const char *buf, size_t len) noexcept
{
  size_t bytes_transferred= 0;
  const int result= SSL_write(m_impl->ssl, buf, len);
  const Status status= ssl_op(result, "write");
  if (result > 0)
  {
    bytes_transferred= result;
  }
  RAFT_LOG_DEBUG_F("raft_tls_stream_verbose")
      << "do_ssl_write " << status << " " << bytes_transferred;
  return {status, bytes_transferred};
}

craft::ClusterIoStream::Result
Raft_tls_stream::write(const craft::ConstBuffer &buf) noexcept
{
  clear_error();
  return do_ssl_write(buf.data(), buf.size());
}

craft::ClusterIoStream::Result
Raft_tls_stream::write(const craft::ConstBufferSequence &cbs) noexcept
{
  clear_error();

  /* If the write buf is non-empty, previous write returned either
   * want_read or want_write. In either case, the write_buf_ must be
   * passed to SSL_write() as it is, unmodified. */
  if (m_impl->write_buf.empty())
  {
    cbs.for_each([this](auto &buf) {
      m_impl->write_buf.append(buf.data(), buf.size());
      if (m_impl->write_buf.size() > m_impl->write_buf_capacity)
      {
        return false; /* Don't grow write buffer excessively. */
      }
      return true;
    });
  }

  auto ret=
      do_ssl_write(m_impl->write_buf.data(), m_impl->write_buf.size());

  if (ret.status == Status::success)
  {
    /* Partial writes don't occur, unless SSL_MODE_ENABLE_PARTIAL_WRITE is
     * enabled. Leave the check and logging here as a safety measure in case
     * the SSL_MODE_ENABLE_PARTIAL_WRITE flag is enabled. */
    if (ret.bytes_transferred < m_impl->write_buf.size()) {
      raft::log_warn() << "Unexpected partial write " << ret.bytes_transferred
                       << " of " << m_impl->write_buf.size() << " from "
                       << to_string(local_address_) << " to "
                       << to_string(remote_address_);
      m_last_error= craft::make_system_error_code(EAGAIN);
      ret.status= Status::error;
      ret.bytes_transferred= 0;
    }
    m_impl->trim_write_buf();
  }

  return ret;
}

craft::ClusterIoStream::Status Raft_tls_stream::shutdown() noexcept
{
  clear_error();
  return ssl_op(SSL_shutdown(m_impl->ssl), "shutdown");
}

std::optional<craft::Address> sock_address(MYSQL_SOCKET &sock)
{
  struct sockaddr_storage addr;
  socklen_t addr_len= sizeof(addr);
  ::memset(&addr, 0, addr_len);
  if (mysql_socket_getsockname(sock, (struct sockaddr *) &addr, &addr_len))
  {
    raft::log_warn() << "Could not get sockname for " << sock.fd << ": "
                     << ::strerror(errno);
    return std::nullopt;
  }
  return craft::make_address(addr, addr_len);
}

std::optional<craft::Address> Raft_tls_stream::obtain_local_address() const noexcept
try
{
  return sock_address(m_impl->socket);
}
catch (const std::exception& e)
{
  RAFT_LOG_DEBUG_F("raft_tls_stream")
      << "Raft_tls_stream::local_address(): " << e.what();
  return std::nullopt;
}

std::optional<craft::Address> Raft_tls_stream::obtain_remote_address() const noexcept
try
{
  struct sockaddr_storage addr;
  socklen_t addr_len= sizeof(addr);
  ::memset(&addr, 0, addr_len);
  if (mysql_socket_getpeername(m_impl->socket, (struct sockaddr *) &addr,
                               &addr_len))
  {
    RAFT_LOG_DEBUG_F("raft_tls_stream")
        << "Could not get peername for " << m_impl->socket.fd << ": "
        << ::strerror(errno);
    return std::nullopt;
  }
  return craft::make_address(addr, addr_len);
}
catch (const std::exception& e)
{
  RAFT_LOG_DEBUG_F("raft_tls_stream")
      << "Raft_tls_stream::remote_address(): " << e.what();
  return std::nullopt;
}

void Raft_tls_stream::record_endpoint_addresses(
    const std::optional<craft::Address> &remote) noexcept
{
  local_address_= obtain_local_address();
  if (remote)
    remote_address_= remote;
  else
    remote_address_= obtain_remote_address();

  std::ostringstream id;
  id << '(' << to_string(local_address_) << " <-> "
      << to_string(remote_address_) << ") fd=" << native();
  log_id_= id.str();
}

std::optional<craft::Address> Raft_tls_stream::local_address() const noexcept
{
  return local_address_;
}

std::optional<craft::Address> Raft_tls_stream::remote_address() const noexcept
{
  return remote_address_;
}

NativeHandle Raft_tls_stream::native() const noexcept
{
  return NativeHandle(mysql_socket_getfd(m_impl->socket));
}

int Raft_tls_stream::protocol() const noexcept
{
  return m_impl->socket.address_family;
}

void Raft_tls_stream::clear_error() noexcept
{
  m_last_error= craft::ErrorCode{};
}

craft::ErrorCode Raft_tls_stream::last_error() const noexcept
{
  return m_last_error;
}


namespace
{
#if defined(__GNUG__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
#endif /* _GNUG_ */
const static class Raft_tls_error_category : public boost::system::error_category
{
public:
  ~Raft_tls_error_category()= default;
  const char *name() const noexcept override { return "raft_tls"; }
  std::string message(int ev) const override
  {
    const char *err= ERR_reason_error_string(ev);
    if (err)
    {
      return err;
    }
    return "unknown";
  }
  using boost::system::error_category::message;
} raft_tls_error_category;
#if defined(__GNUG__)
#pragma GCC diagnostic pop
#endif /* _GNUG_ */
} /* namespace */

craft::ClusterIoStream::Status Raft_tls_stream::ssl_op(int result,
                                                      const char *op) noexcept
{
  using craft::ClusterIoStream;
  /* Save possibly set errno which may be overridden by following function
   * calls or debug logging. */
  const int errno_save= errno;
  const int ssl_error= SSL_get_error(m_impl->ssl, result);
  RAFT_LOG_DEBUG_F("raft_tls_stream_verbose")
      << "SSL op " << op << " result " << result << " ssl_error " << ssl_error
      << " on " << log_id();
  switch (ssl_error)
  {
  case SSL_ERROR_NONE:
    RAFT_LOG_DEBUG_F("raft_tls_stream_verbose") << "ssl_error_none";
    return Status::success;
  case SSL_ERROR_ZERO_RETURN:
    RAFT_LOG_DEBUG_F("raft_tls_stream")
        << "ssl_error_zero_return on " << log_id();

    return Status::eof;
  case SSL_ERROR_WANT_READ:
    RAFT_LOG_DEBUG_F("raft_tls_stream")
        << "ssl_error_want_read on " << log_id();

    return Status::want_read;
  case SSL_ERROR_WANT_WRITE:
    RAFT_LOG_DEBUG_F("raft_tls_stream")
        << "ssl_error_want_write on " << log_id();

    return Status::want_write;
  case SSL_ERROR_SYSCALL: {
    /*
      If SSL error queue is empty, try errno. If there is still no
      non-zero error, assume eof.
    */

    int err= ERR_get_error();
    RAFT_LOG_DEBUG_F("raft_tls_stream")
        << "ssl_error_syscall ERR_get_error " << err << " errno " << errno_save
        << " on " << log_id();
    if (err == 0)
    {
      err= errno_save;
    }
    if (err == 0)
    {
      return Status::eof;
    }
    m_last_error= craft::make_system_error_code(err);
    return Status::error;
  }
  case SSL_ERROR_SSL: {
    unsigned long sys_error= ERR_get_error();
    m_last_error=
        craft::ErrorCode{static_cast<int>(sys_error), raft_tls_error_category};
    RAFT_LOG_DEBUG_F("raft_tls_stream")
        << "ssl_error_ssl " << m_last_error << " on " << log_id();
    return Status::error;
  }
  default:
    break;
  }
#ifdef HAVE_WOLFSSL
  m_last_error=
      craft::ErrorCode{static_cast<int>(ssl_error), raft_tls_error_category};
  RAFT_LOG_DEBUG_F("raft_tls_stream")
      << "wolfssl error " << m_last_error << " " << m_last_error.message()
      << " on " << log_id();
  char errstr[80];
  RAFT_LOG_DEBUG_F("raft_tls_stream")
      << "wolfssl error string " << wolfSSL_ERR_error_string(ssl_error, errstr)
      << " on " << log_id();
#else
  m_last_error= craft::make_system_error_code(EPROTO);
  RAFT_LOG_DEBUG_F("raft_tls_stream")
      << "unhandled SSL error " << ssl_error << " "
      << ERR_reason_error_string(ssl_error) << " on " << log_id();
#endif
  return Status::error;
}

/** Render a certificate time, e.g. "Apr  1 00:00:00 2020 GMT". Empty if
    it cannot be rendered. */
static std::string raft_tls_time_string(const ASN1_TIME *time) noexcept
{
  std::string result;
  BIO *bio= time ? BIO_new(BIO_s_mem()) : nullptr;

  if (!bio)
  {
    return result;
  }
  if (ASN1_TIME_print(bio, time))
  {
    char *data= nullptr;
    const long len= BIO_get_mem_data(bio, &data);

    if (data && len > 0)
    {
      result.assign(data, static_cast<size_t>(len));
    }
  }
  BIO_free(bio);
  return result;
}

void Raft_tls_stream::notify_SSL_info() noexcept
{
  SSL *ssl = m_impl->ssl;

  if (server_handlers && server_handlers->notify_SSL_info)
  {
    try
    {
      clear_error();
      std::string cipher;
      std::string subject;
      std::string issuer;
      std::string version;
      std::string not_before;
      std::string not_after;

      cipher = SSL_get_cipher(ssl);
      X509* ssl_cert = SSL_get_peer_certificate(ssl);
      if (ssl_cert != nullptr)
      {
        char *buf = X509_NAME_oneline(X509_get_subject_name(ssl_cert), 0, 0);
        if (buf)
        {
          subject = buf;
          OPENSSL_free(buf);
        }
        buf = X509_NAME_oneline(X509_get_issuer_name(ssl_cert), 0, 0);
        if (buf)
        {
          issuer = buf;
          OPENSSL_free(buf);
        }
        not_before= raft_tls_time_string(X509_get0_notBefore(ssl_cert));
        not_after= raft_tls_time_string(X509_get0_notAfter(ssl_cert));
        X509_free(ssl_cert);
      }

      version = SSL_get_version(ssl);

      rrp_const_buf_t cipher_buf{cipher.data(), cipher.size()};
      rrp_const_buf_t issuer_buf{issuer.data(), issuer.size()};
      rrp_const_buf_t subject_buf{subject.data(), subject.size()};
      rrp_const_buf_t version_buf{version.data(), version.size()};

      server_handlers->notify_SSL_info(server_handlers->context,
                                       this,
                                       cipher_buf, subject_buf,
                                       issuer_buf, version_buf);

      if (server_handlers->notify_TLS_details)
      {
        const craft::TlsMode mode= raft_resolve_tls_mode();
        const char *const mode_name= craft::tls_mode_to_string(mode);
        std::string verify;

        /* Under encrypt the peer certificate is not verified, so there
           is no result to report. */
        if (mode == craft::TlsMode::verify_ca)
        {
          const long result= SSL_get_verify_result(ssl);
          verify= (result == X509_V_OK)
                      ? "OK"
                      : X509_verify_cert_error_string(result);
        }

        rrp_const_buf_t mode_buf{mode_name, strlen(mode_name)};
        rrp_const_buf_t verify_buf{verify.data(), verify.size()};
        rrp_const_buf_t not_before_buf{not_before.data(), not_before.size()};
        rrp_const_buf_t not_after_buf{not_after.data(), not_after.size()};

        server_handlers->notify_TLS_details(server_handlers->context,
                                            this,
                                            mode_buf, verify_buf,
                                            not_before_buf, not_after_buf);
      }
    }
    catch(const std::exception& e)
    {
      RAFT_LOG_DEBUG_F("raft_tls_stream")
        << "Raft_tls_stream::notify_SSL_info(): " << e.what();
    }
  }
}

/*
  Raft_tls_acceptor
*/

struct Raft_tls_acceptor::Impl
{
  Impl(const craft::Address& addr)
  {
    address= addr;
    socket= mysql_socket_invalid();
  }
  craft::Address address;
  MYSQL_SOCKET socket;
};

Raft_tls_acceptor::Raft_tls_acceptor(std::unique_ptr<Impl> impl)
    : m_impl{std::move(impl)}
{
  DBUG_ASSERT(mysql_socket_getfd(m_impl->socket) != INVALID_SOCKET);
}

Raft_tls_acceptor::~Raft_tls_acceptor()
{
  if (mysql_socket_getfd(m_impl->socket) != INVALID_SOCKET)
  {
    mysql_socket_close(m_impl->socket);
    m_impl->socket= mysql_socket_invalid();
  }
}

std::optional<craft::Address> Raft_tls_acceptor::listen_address() const noexcept
try
{
  return sock_address(m_impl->socket);
}
catch (const std::exception &e)
{
  raft::log_warn() << "Raft_tls_acceptor::listen_address(): " << e.what();
  return std::nullopt;
}

static int set_fd_cloexec(int fd) noexcept
{
  // Close on execve()
  int flags= FD_CLOEXEC;
  if (::fcntl(fd, F_SETFD, flags) == -1)
  {
    return 1;
  }
  return 0;
}

static int set_fd_options(int fd) noexcept
{
  set_fd_cloexec(fd);
  // Disable the Nagle algorithm (TCP_NODELAY)
  int opt= 1;
  if (::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt)) < 0)
  {
    raft::log_error() << "Failed to disable Nagle algorithm on file descriptor";
    return 1;
  }

  // Set the accepted socket to non-blocking mode
  int flags= ::fcntl(fd, F_GETFL, 0);
  if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
  {
    raft::log_error() << "Failed to set accepted socket to non-blocking mode";
    return 1;
  }
  return 0;
}

#ifdef HAVE_WOLFSSL
static bool would_block(int err) noexcept
{
  return err == EAGAIN || err == EWOULDBLOCK;
}
static int raft_wolfssl_return(int ret, int on_block) noexcept
{
  if (ret > 0) return ret;
  if (ret == 0) return WOLFSSL_CBIO_ERR_CONN_CLOSE;
  if (would_block(errno)) {
    return on_block;
  }
  return WOLFSSL_CBIO_ERR_GENERAL;
}

static int raft_wolfssl_recv(WOLFSSL* ssl, char* buf, int sz, void*) noexcept
{
  return raft_wolfssl_return(recv(SSL_get_fd(ssl), buf, sz, 0),
                              WOLFSSL_CBIO_ERR_WANT_READ);
}

static int raft_wolfssl_send(WOLFSSL* ssl, char* buf, int sz, void*) noexcept
{
  return raft_wolfssl_return(send(SSL_get_fd(ssl), buf, sz, MSG_NOSIGNAL),
                              WOLFSSL_CBIO_ERR_WANT_WRITE);
}
#endif /* HAVE_WOLFSSL */

std::unique_ptr<craft::ClusterIoStream> Raft_tls_acceptor::accept() noexcept
try
{
  sockaddr_storage addr_storage{};
  socklen_t addr_len= sizeof(addr_storage);

  RAFT_LOG_DEBUG_F("raft_tls_acceptor") << "Accepting";

  auto impl= std::make_unique<Raft_tls_stream::Impl>();
  {
    // Accept a connection
    int accepted_fd=
        ::accept(m_impl->socket.fd,
                 reinterpret_cast<sockaddr *>(&addr_storage), &addr_len);
    if (accepted_fd < 0)
    {
      raft::log_warn() << "Failed to accept connection at "
                       << to_string(listen_address()) << ": "
                       << ::strerror(errno);
      return {};
    }

    mysql_socket_setfd(&impl->socket,
                       accepted_fd); /* impl owns accepted_fd now */
    impl->socket.address_family= addr_storage.ss_family;
  }

  if (set_fd_options(mysql_socket_getfd(impl->socket)))
  {
    raft::log_error() << "Failed to set fd_options on "
                      << mysql_socket_getfd(impl->socket);
    return {};
  }

  /* Read per connection, so that a reload applies to it. */
  impl->vio_ssl= acceptor_ssl.get();
  if (!impl->vio_ssl)
  {
    raft::log_warn() << "Failed to accept, acceptor has no valid vio_ssl ";
    return {};
  }

#ifdef HAVE_WOLFSSL
  wolfSSL_SetIORecv(impl->vio_ssl->ssl_context, raft_wolfssl_recv);
  wolfSSL_SetIOSend(impl->vio_ssl->ssl_context, raft_wolfssl_send);
#endif /* HAVE_WOLFSSL */

  impl->ssl= SSL_new(impl->vio_ssl->ssl_context);
  if (!impl->ssl)
  {
    raft::log_error() << "Failed to create new SSL";
    return {};
  }
  SSL_set_fd(impl->ssl, mysql_socket_getfd(impl->socket));

  return std::make_unique<Raft_tls_stream>(std::move(impl), std::nullopt);
}
catch (const std::exception &e)
{
  raft::log_error() << "Caught exception while accepting a connection: "
                   << e.what();
  return {};
}

NativeHandle Raft_tls_acceptor::native() const noexcept
{
  return NativeHandle(mysql_socket_getfd(m_impl->socket));
}

int Raft_tls_acceptor::protocol() const noexcept
{
  return m_impl->socket.address_family;
}

/*
  Raft_tls_factory
*/
Raft_tls_factory::Raft_tls_factory()
{
/* In order to enable verbose output from wolfssl,
 * pass CFLAGS="-DDEBUG_WOLFSSL" CXXFLAGS="-DDEBUG_WOLFSSL" env to
 * cmake when building with wolfssl (-DWITH_SSL=bundled) */
#if defined(HAVE_WOLFSSL) && defined(DEBUG_WOLFSSL)
  wolfSSL_SetLoggingCb([](const int logLevel, const char *const logMessage) {
    raft::log_info() << "wolfssl(" << logLevel << "): " << logMessage;
  });
  wolfSSL_Debugging_ON();
#endif /* HAVE_WOLFSSL */
}

Raft_tls_factory::~Raft_tls_factory()= default;

std::unique_ptr<craft::ClusterIoStreamAcceptor>
Raft_tls_factory::listen(const craft::Address &address) noexcept
try
{
  // Determine the address family (IPv4 or IPv6)
  int domain= (address.ip().is_v6()) ? AF_INET6 : AF_INET;

  RAFT_LOG_DEBUG_F("raft_tls_factory") << "Listening at " << address;

  // Create a socket
  int fd= ::socket(domain, SOCK_STREAM, 0);
  if (fd < 0)
  {
    raft::log_error() << "Failed to create socket for listening at "
                      << address;
    return {};
  }

  auto impl= std::make_unique<Raft_tls_acceptor::Impl>(address);
  mysql_socket_setfd(&impl->socket, fd); /* Owns fd now */
  impl->socket.address_family= domain;
  if (set_fd_cloexec(mysql_socket_getfd(impl->socket)))
  {
    raft::log_error() << "Failed to set FD_CLOEXEC for " << address;
    return {};
  }
  // Allow address reuse
  int opt= 1;
  if (::setsockopt(mysql_socket_getfd(impl->socket), SOL_SOCKET, SO_REUSEADDR,
                   &opt, sizeof(opt)) < 0)
  {
    raft::log_error() << "Failed to set socket options for " << address;
    return {};
  }

  // Bind the socket to the address
  if (domain == AF_INET)
  {
    sockaddr_in addr{};
    addr.sin_family= AF_INET;
    addr.sin_port= htons(address.port());
    if (::inet_pton(AF_INET, address.ip().to_string().c_str(),
                    &addr.sin_addr) <= 0)
    {
      raft::log_error() << "Invalid IPv4 address " << address;
      return {};
    }

    if (::bind(mysql_socket_getfd(impl->socket),
               reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0)
    {
      raft::log_error() << "Failed to bind IPv4 address " << address;
      return {};
    }
  }
  else
  { // IPv6
    sockaddr_in6 addr{};
    addr.sin6_family= AF_INET6;
    addr.sin6_port= htons(address.port());
    if (::inet_pton(AF_INET6, address.ip().to_string().c_str(),
                    &addr.sin6_addr) <= 0)
    {
      raft::log_error() << "Invalid IPv6 address " << address;
      return {};
    }

    if (::bind(mysql_socket_getfd(impl->socket),
               reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0)
    {
      raft::log_error() << "Failed to bind IPv6 address " << address;
      return {};
    }
  }

  {
    std::shared_ptr<struct st_VioSSLFd> vio_ssl= raft_make_acceptor_ssl();
    if (!vio_ssl)
      return {};
    acceptor_ssl.set(std::move(vio_ssl));
  }

  // Start listening for connections
  if (::listen(mysql_socket_getfd(impl->socket), SOMAXCONN) < 0)
  {
    raft::log_error() << "Failed to listen on socket at " << address;
    return {};
  }

  return std::make_unique<Raft_tls_acceptor>(std::move(impl));
}
catch (const std::exception& e)
{
  raft::log_error() << "Caught exception while trying to listen at " << address
                    << ": " << e.what();
  return {};
}

std::unique_ptr<craft::ClusterIoStream> Raft_tls_factory::connect(
    const craft::Address &address,
    const std::optional<const craft::Address> &bind_address) noexcept
try
{
  // Determine the address family (IPv4 or IPv6)
  int domain= (address.ip().is_v6()) ? AF_INET6 : AF_INET;

  // Create a socket
  int fd= ::socket(domain, SOCK_STREAM, 0);
  if (fd < 0)
  {
    raft::log_error() << "Failed to create socket for " << address;
  }

  RAFT_LOG_DEBUG_F("raft_tls_factory")
      << "Opened socket fd=" << fd << " for connecting to " << address;

  auto impl= std::make_unique<Raft_tls_stream::Impl>();
  mysql_socket_setfd(&impl->socket, fd); /* owns */
  impl->socket.address_family= domain;

  if (set_fd_options(mysql_socket_getfd(impl->socket)))
  {
    raft::log_error() << "Failed to set socket options for " << address;
    return {};
  }

  // Bind the socket to bind_address if provided
  if (bind_address.has_value())
  {
    const auto &bind_addr= bind_address.value();
    if (domain == AF_INET)
    {
      sockaddr_in addr{};
      addr.sin_family= AF_INET;
      addr.sin_port= htons(bind_addr.port());
      if (::inet_pton(AF_INET, bind_addr.ip().to_string().c_str(),
                      &addr.sin_addr) <= 0)
      {
        raft::log_error() << "Invalid IPv4 bind address " << bind_address.value();
        return {};
      }

      if (::bind(mysql_socket_getfd(impl->socket),
                 reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0)
      {
        raft::log_error() << "Failed to bind IPv4 address " << bind_address.value();
        return {};
      }
    }
    else
    { // IPv6
      sockaddr_in6 addr{};
      addr.sin6_family= AF_INET6;
      addr.sin6_port= htons(bind_addr.port());
      if (::inet_pton(AF_INET6, bind_addr.ip().to_string().c_str(),
                      &addr.sin6_addr) <= 0)
      {
        raft::log_error() << "Invalid IPv6 bind address " << bind_address.value();
        return {};
      }

      if (::bind(mysql_socket_getfd(impl->socket),
                 reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0)
      {
        raft::log_error() << "Failed to bind IPv6 address " << bind_address.value();
        return {};
      }
    }
  }

  // Prepare the address structure for connecting
  if (domain == AF_INET)
  {
    sockaddr_in addr{};
    addr.sin_family= AF_INET;
    addr.sin_port= htons(address.port());
    if (::inet_pton(AF_INET, address.ip().to_string().c_str(),
                    &addr.sin_addr) <= 0)
    {
      raft::log_error() << "Invalid IPv4 address " << address;
      return {};
    }

    // Attempt to connect
    if (::connect(mysql_socket_getfd(impl->socket),
                  reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0 &&
        errno != EINPROGRESS)
    {
      raft::log_error() << "Failed to connect to IPv4 address " << address;
      return {};
    }
  }
  else
  { // IPv6
    sockaddr_in6 addr{};
    addr.sin6_family= AF_INET6;
    addr.sin6_port= htons(address.port());
    if (::inet_pton(AF_INET6, address.ip().to_string().c_str(),
                    &addr.sin6_addr) <= 0)
    {
      raft::log_error() << "Invalid IPv6 address " << address;
      return {};
    }

    // Attempt to connect
    if (::connect(mysql_socket_getfd(impl->socket),
                  reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0 &&
        errno != EINPROGRESS)
    {
      raft::log_error() << "Failed to connect to IPv6 address " << address;
      return {};
    }
  }

  /* raft_ssl_client_cert and raft_ssl_client_key, when either is set,
     replace the pair the node presents on connections it accepts. */
  const bool client_pair= !raft_tls_option_unset(raft_ssl_client_cert) ||
                          !raft_tls_option_unset(raft_ssl_client_key);
  enum enum_ssl_init_error error= SSL_INITERR_NOERROR;
  impl->vio_ssl= std::shared_ptr<struct st_VioSSLFd>{
      new_VioSSLConnectorFd(
          raft_tls_opt(client_pair ? raft_ssl_client_key : raft_ssl_key),
          raft_tls_opt(client_pair ? raft_ssl_client_cert : raft_ssl_cert),
          raft_tls_opt(raft_ssl_ca), raft_tls_opt(raft_ssl_capath),
          raft_tls_opt(raft_ssl_cipher), &error, raft_tls_opt(raft_ssl_crl),
          raft_tls_opt(raft_ssl_crlpath)),
      Raft_vio_ssl_deleter{}};
  if (!impl->vio_ssl)
  {
    raft::log_error() << "Failed to connect, could not create a new vio_ssl "
                      << error << " " << sslGetErrString(error);
    return {};
  }

#ifdef HAVE_WOLFSSL
  wolfSSL_SetIORecv(impl->vio_ssl->ssl_context, raft_wolfssl_recv);
  wolfSSL_SetIOSend(impl->vio_ssl->ssl_context, raft_wolfssl_send);
#endif /* HAVE_WOLFSSL */

  if (!raft_apply_ssl_policy(impl->vio_ssl->ssl_context))
    return {};

  impl->ssl= SSL_new(impl->vio_ssl->ssl_context);
  if (!impl->ssl)
  {
    raft::log_error() << "Failed to create a new SSL struct";
    return {};
  }
  SSL_set_fd(impl->ssl, mysql_socket_getfd(impl->socket));

  return std::make_unique<Raft_tls_stream>(std::move(impl), address);
}
catch (const std::exception& e)
{
  raft::log_error() << "Caught exception while trying to connect "
   << e.what();
   return {};
}

bool raft_reload_ssl() noexcept
{
  if (raft_resolve_tls_mode() == craft::TlsMode::disabled)
  {
    raft::log_error() << "Cannot reload TLS material: raft_tls_mode is "
                         "'disabled', so cluster connections do not use TLS";
    return false;
  }

  /* Never install material that cannot deliver the mode. */
  if (!raft_check_tls_config())
    return false;

  /* Initiated connections build their context in connect(), so only the
     acceptor context needs replacing. */
  std::shared_ptr<struct st_VioSSLFd> vio_ssl= raft_make_acceptor_ssl();
  if (!vio_ssl)
  {
    raft::log_error() << "Failed to reload raft TLS material. The material "
                         "in force is kept.";
    return false;
  }
  acceptor_ssl.set(std::move(vio_ssl));
  raft::log_info() << "Raft TLS material reloaded";
  return true;
}

void raft_release_tls_material() noexcept
{
  acceptor_ssl.set(nullptr);
}

static craft::TcpStreamFactory tcp_factory{};
static Raft_tls_factory tls_factory{};
craft::ClusterIoStreamFactory &get_raft_stream_factory()
{
  if (raft_resolve_tls_mode() == craft::TlsMode::disabled)
    return tcp_factory;
  return tls_factory;
}
