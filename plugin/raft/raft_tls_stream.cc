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
#include "craft/tcp_stream.hpp"

#include <openssl/x509v3.h>
#include <openssl/err.h>

unsigned long int raft_have_ssl;
char *raft_ssl_key;
char *raft_ssl_cert;
char *raft_ssl_ca;
char *raft_ssl_capath;
char *raft_ssl_cipher;
char *raft_ssl_crl;
char *raft_ssl_crlpath;
unsigned long long raft_tls_version;
char *raft_ssl_ciphersuites;
my_bool raft_ssl_verify_server_cert;
unsigned int raft_ssl_verify_depth;
unsigned int raft_ssl_verbose;

/*
  Raft_tls_stream
*/

namespace {
struct Raft_vio_ssl_deleter
{
  void operator()(void *ptr) {
    struct st_VioSSLFd* fd = static_cast<struct st_VioSSLFd*>(ptr);
    SSL_CTX_free(fd->ssl_context);
    my_free(fd);
  }
};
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

static std::string get_x509_extension_info(X509 *cert)
{
  std::string info;
  int ext_count = X509_get_ext_count(cert);

  for (int i = 0; i < ext_count; i++)
  {
    X509_EXTENSION *ext = X509_get_ext(cert, i);
    if (!ext) continue;

    ASN1_OBJECT *obj = X509_EXTENSION_get_object(ext);
    if (!obj) continue;

    char obj_buf[256];
    int nid = OBJ_obj2nid(obj);
    const char *sn = OBJ_nid2sn(nid);

    if (sn)
    {
      info += std::string(sn) + "; ";
    }
    else
    {
      OBJ_obj2txt(obj_buf, sizeof(obj_buf), obj, 1);
      info += std::string(obj_buf) + "; ";
    }
  }

  return info;
}

static std::string get_certificate_details(X509 *cert)
{
  std::string details;

  // Get serial number
  ASN1_INTEGER *serial = X509_get_serialNumber(cert);
  if (serial)
  {
    BIGNUM *bn = ASN1_INTEGER_to_BN(serial, NULL);
    if (bn)
    {
      char *serial_str = BN_bn2hex(bn);
      if (serial_str)
      {
        details += "Serial: " + std::string(serial_str) + "; ";
        OPENSSL_free(serial_str);
      }
      BN_free(bn);
    }
  }

  // Get validity period
  ASN1_TIME *not_before = X509_get_notBefore(cert);
  ASN1_TIME *not_after = X509_get_notAfter(cert);

  if (not_before)
  {
    BIO *bio = BIO_new(BIO_s_mem());
    if (bio)
    {
      ASN1_TIME_print(bio, not_before);
      char *data;
      long len = BIO_get_mem_data(bio, &data);
      details += "NotBefore: " + std::string(data, len) + "; ";
      BIO_free(bio);
    }
  }

  if (not_after)
  {
    BIO *bio = BIO_new(BIO_s_mem());
    if (bio)
    {
      ASN1_TIME_print(bio, not_after);
      char *data;
      long len = BIO_get_mem_data(bio, &data);
      details += "NotAfter: " + std::string(data, len) + "; ";
      BIO_free(bio);
    }
  }

  // Get extensions
  std::string ext_info = get_x509_extension_info(cert);
  if (!ext_info.empty())
  {
    details += "Extensions: " + ext_info;
  }

  return details;
}

/** Helper function to log certificate details */
static void log_certificate_details(X509* cert, const char* cert_type)
{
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
      std::string not_before_str(not_before, size_t(len));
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
      std::string not_after_str(not_after, size_t(len));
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

// Certificate verification callback with detailed diagnostics
static int raft_ssl_verify_callback(int preverify_ok, X509_STORE_CTX *ctx)
{
  X509 *cert= X509_STORE_CTX_get_current_cert(ctx);
  int err= X509_STORE_CTX_get_error(ctx);
  int depth= X509_STORE_CTX_get_error_depth(ctx);

  // Log certificate information
  if (cert)
  {
    std::string subject= print_x509_name(X509_get_subject_name(cert));
    std::string issuer= print_x509_name(X509_get_issuer_name(cert));
    std::string cert_details= get_certificate_details(cert);

    raft::log_info() << "Certificate at depth " << depth
                    << " (preverify_ok=" << preverify_ok << ")";
    log_certificate_details(cert, "server");
  }
  else
  {
    raft::log_info() << "No certificate at depth " << depth
                    << " (preverify_ok=" << preverify_ok << ")";
  }

  // Log verification errors with detailed information
  if (!preverify_ok)
  {
    const char *err_string= X509_verify_cert_error_string(err);
    RAFT_LOG_DEBUG_F("raft_tls_verify")
        << "Verification failed at depth " << depth << ", error " << err
        << ": " << err_string;

    // Log certificate chain for context
    STACK_OF(X509) *chain= X509_STORE_CTX_get_chain(ctx);
    if (chain)
    {
      int chain_len= sk_X509_num(chain);
      RAFT_LOG_DEBUG_F("raft_tls_verify")
          << "Certificate chain length: " << chain_len;
      for (int i= 0; i < chain_len && i < 3; i++) // Limit to first 3 certs
      {
        X509 *chain_cert= sk_X509_value(chain, i);
        if (chain_cert)
        {
          std::string chain_subject=
              print_x509_name(X509_get_subject_name(chain_cert));
          RAFT_LOG_DEBUG_F("raft_tls_verify")
              << "Chain[" << i << "]: " << chain_subject;
        }
      }
    }
  }

  /* Liberally accept connections if SSL is not configured to verify peers */
  if (!raft_ssl_verify_server_cert)
  {
    return 1;
  }

  return preverify_ok;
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
        X509_free(ssl_cert);
      }

      version = SSL_get_version(ssl);

      rrp_const_buf_t cipher_buf{cipher.data(), cipher.size()};
      rrp_const_buf_t issuer_buf{issuer.data(), issuer.size()};
      rrp_const_buf_t subject_buf{subject.data(), subject.size()};
      rrp_const_buf_t version_buf{version.data(), version.size()};

      server_handlers->notify_SSL_info(server_handlers->context,
                                       this,
                                       cipher_buf, issuer_buf,
                                       subject_buf, version_buf);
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
  std::shared_ptr<struct st_VioSSLFd> vio_ssl{};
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

  /* No need to set up verify callback as shared vio_ssl is used for
   * accepted connections and the verify callback is set up before
   * starting to listen. */
  impl->vio_ssl= m_impl->vio_ssl;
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

  enum enum_ssl_init_error error= SSL_INITERR_NOERROR;
  impl->vio_ssl= std::shared_ptr<struct st_VioSSLFd>{
    new_VioSSLAcceptorFd(raft_ssl_key, raft_ssl_cert, raft_ssl_ca,
                         raft_ssl_capath, raft_ssl_cipher, &error, raft_ssl_crl,
                         raft_ssl_crlpath, raft_tls_version, nullptr),
    Raft_vio_ssl_deleter{}};
  if (!impl->vio_ssl) {
    raft::log_error() << "Could not create VIO SSL for acceptor: " << error
                      << sslGetErrString(error);
    return {};
  }
  switch (raft_have_ssl)
  {
  case RAFT_HAVE_SSL_YES:
  {
    SSL_CTX_set_verify(impl->vio_ssl->ssl_context,
                       raft_ssl_verify_server_cert ?
                         SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT : SSL_VERIFY_PEER,
                       raft_ssl_verify_callback);
    break;
  }
  case RAFT_HAVE_SSL_NO:
  case RAFT_HAVE_SSL_DISABLED:
    SSL_CTX_set_verify(impl->vio_ssl->ssl_context, SSL_VERIFY_NONE,
                       raft_ssl_verify_callback);
    break;
  default:
    /* Unknown wsrep_ssl_mode, not changing SSL verify mode */
    break;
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

  enum enum_ssl_init_error error= SSL_INITERR_NOERROR;
  impl->vio_ssl= std::shared_ptr<struct st_VioSSLFd>{
      new_VioSSLConnectorFd(raft_ssl_key, raft_ssl_cert, raft_ssl_ca,
                            raft_ssl_capath, raft_ssl_cipher, &error,
                            raft_ssl_crl, raft_ssl_crlpath),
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

  switch (raft_have_ssl)
  {
  case RAFT_HAVE_SSL_YES:
  {
    if (raft_ssl_verify_server_cert)
    {
      SSL_CTX_set_verify(impl->vio_ssl->ssl_context,
                         SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
                         raft_ssl_verify_callback);
      break;
    }
  }
  /* fallthrough */
  case RAFT_HAVE_SSL_NO:
  case RAFT_HAVE_SSL_DISABLED:
    SSL_CTX_set_verify(impl->vio_ssl->ssl_context, SSL_VERIFY_NONE,
                       raft_ssl_verify_callback);
    break;
  default:
    /* Unknown wsrep_ssl_mode, not changing SSL verify mode */
    break;
  }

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

static craft::TcpStreamFactory tcp_factory{};
static Raft_tls_factory tls_factory{};
craft::ClusterIoStreamFactory &get_raft_stream_factory()
{
  // If no ssl or ssl is disabled use tcp
  if (raft_have_ssl == RAFT_HAVE_SSL_NO || raft_have_ssl == RAFT_HAVE_SSL_DISABLED)
    return tcp_factory;
  else
    return tls_factory;
}
