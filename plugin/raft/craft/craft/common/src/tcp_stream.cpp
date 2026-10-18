/*
 * Copyright (C) 2025,2026 MariaDB plc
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

#include "craft/tcp_stream.hpp"

#include "craft/const_buffer_sequence.hpp"
#include "craft/logger.hpp"
#include "craft/mutable_buffer.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <netinet/in.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

// Enable hex dump logging for debugging
// #define CRAFT_TCP_STREAM_HEX_DUMP_DEBUG

#ifdef CRAFT_TCP_STREAM_HEX_DUMP_DEBUG
#include <iomanip>
#include <sstream>

namespace {
void log_hex_dump(const char* prefix, const void* data, size_t size)
{
  std::ostringstream hex_dump;
  const char* bytes = static_cast<const char*>(data);
  hex_dump << prefix;
  hex_dump << " " << data << " (" << size << ")";
  hex_dump << "\n          ";
  for (size_t i = 0; i < size; ++i) {
    hex_dump << std::hex << std::setfill('0') << std::setw(2)
             << (static_cast<unsigned char>(bytes[i]) & 0xFF) << " ";
    if ((i + 1) % 16 == 0)
      hex_dump << "\n          ";
  }
  LOG_DEBUG_F("tcp_stream") << hex_dump.str();
}
} // anonymous namespace
#endif

//
// Stream
//
static const char* domain_to_str(int domain)
{
  switch(domain)
  {
    case AF_UNIX:
      return "UNIX socket";
    case AF_INET:
      return "TCPv4";
    case AF_INET6:
      return "TCPv6";
    default:
      assert(0);
      return "other";
  }
}

craft::TcpStream::TcpStream(ClusterIoStream::NativeHandle socket, int domain)
  : socket_ { socket }
  , local_address_{}
  , remote_address_{}
  , log_id_{}
  , last_system_error_ { 0 }
  , domain_{domain}
{
  LOG_DEBUG_F("tcp_stream_factory") << "Opened " << domain_str() << " connection fd=" << socket_;
}

static std::string to_string(const std::optional<craft::Address>& addr)
{
  return addr ? addr->to_string() : "undefined";
}

craft::TcpStream::~TcpStream() noexcept
{
  if (socket_.close()) {
    int err = errno;
    craft::log_warn() << "Failed to close socket " << socket_
                      << " with error: " << ::strerror(err);
    assert(0);
  }

  LOG_DEBUG_F("tcp_stream_factory")
    << "Closed " << domain_str() << " connection " << log_id();
}

craft::ClusterIoStream::Status craft::TcpStream::client_handshake() noexcept
{
  return Status::success;
}

craft::ClusterIoStream::Status craft::TcpStream::server_handshake() noexcept
{
  return Status::success;
}

void craft::TcpStream::report_read_error(int error)
{
  last_system_error_ = error;
  switch (error) {
  case ECONNRESET:
    break;
  default:
    craft::log_warn() << "Failed to read from socket: " << ::strerror(error)
                      << " " << log_id();
  }
}

static bool would_block(int err)
{
#if EAGAIN == EWOULDBLOCK
  return err == EAGAIN;
#else
  return (error == EAGAIN || error == EWOULDBLOCK);
#endif
}

craft::ClusterIoStream::Result craft::TcpStream::read(
  craft::MutableBuffer& buffer) noexcept
{
  Status status { Status::error };
  size_t bytes_transferred = 0;

  ssize_t result = ::read(socket_.get(), buffer.data(), buffer.size());
  const int err = errno;
  LOG_DEBUG_F("tcp_stream") << log_id() << " read MutableBuffer: " << result;
  if (result > 0) {
    status = Status::success;
    bytes_transferred = static_cast<size_t>(result);
  } else if (result == 0) {
    status = Status::eof;
  } else if (would_block(err)) {
    status = Status::want_read;
  } else {
    report_read_error(err);
  }
  return { status, bytes_transferred };
}

craft::ClusterIoStream::Result craft::TcpStream::read(
  Streambuf& buffer) noexcept
{
  Status status { Status::error };
  size_t bytes_transferred = 0;

  /* Note: This fills only the first buffer. Optimally should iterate
   * over prepared buffers and fill as many as possible. Or use readv(). */
  MutableBuffersType buffers = buffer.prepare(1 << 20);
  ssize_t result
    = ::read(socket_.get(), buffer_cast<void*>(buffers), buffer_size(buffers));
  const int err = errno;
  LOG_DEBUG_F("tcp_stream") << log_id() << " read Streabuf from: " << result;

  if (result > 0) {
    status = Status::success;
    bytes_transferred = static_cast<size_t>(result);
    buffer.commit(bytes_transferred);
#ifdef CRAFT_TCP_STREAM_HEX_DUMP_DEBUG
    log_hex_dump("read hex dump:", buffer_cast<const void*>(buffers),
      static_cast<size_t>(result));
#endif
  } else if (result == 0) {
    status = Status::eof;
  } else if (would_block(err)) {
    status = Status::want_read;
  } else {
    report_read_error(err);
  }
  return { status, bytes_transferred };
}

void craft::TcpStream::report_write_error(int error)
{
  last_system_error_ = error;
  switch (error) {
  /* These errors can be expected when nodes */
  case ECONNRESET:
  case EPIPE:
    break;
  case ECONNREFUSED:
    /* This error means that the client cannot connect to the port. */
    break;
  /* The following errors are not expected during normal connection
   * lifecycle. Leave assertion here to catch such a case
   * early. */
  case ENOTCONN:
    /* Socket was not connected before write operation. */
    assert(0);
  default:
    craft::log_warn() << "Failed to write into socket " << ::strerror(error)
                      << " " << log_id();
  }
}

craft::ClusterIoStream::Result craft::TcpStream::write(
  const craft::ConstBuffer& buffer) noexcept
{

  Status status { Status::error };
  size_t bytes_transferred = 0;

  ssize_t result = ::send(socket_.get(), buffer.data(), buffer.size(), MSG_NOSIGNAL);
  const int err = errno;
  LOG_DEBUG_F("tcp_stream")
    << log_id() << " wrote ConstBuffer[" << buffer.size() << "] "
    << ": " << result;

  if (result > 0) {
    status = Status::success;
    bytes_transferred = static_cast<size_t>(result); /* Yes, it is positive */

#ifdef CRAFT_TCP_STREAM_HEX_DUMP_DEBUG
    log_hex_dump("write hex dump:", buffer.data(), static_cast<size_t>(result));
#endif
  } else if (would_block(err)) {
    status = Status::want_write;
  } else {
    report_write_error(err);
  }
  return { status, bytes_transferred };
}

craft::ClusterIoStream::Result craft::TcpStream::write(
  const craft::ConstBufferSequence& cbs) noexcept
{
  Status status { Status::error };
  size_t bytes_transferred = 0;
  std::array<iovec, max_write_buffers> iov;
  size_t iovcnt = 0;
  size_t size = 0;
  cbs.for_each([&](const auto& buf) {
    iov[iovcnt++] = { const_cast<char*>(buf.data()), buf.size() };
    size += buf.size();
    return iovcnt < iov.size();
  });
  msghdr msg {};
  msg.msg_iov = iov.data();
  msg.msg_iovlen = iovcnt;
  ssize_t result = ::sendmsg(socket_.get(), &msg, MSG_NOSIGNAL);
  const int err = errno;
  LOG_DEBUG_F("tcp_stream") << "wrote ConstBufferSequence[" << size << "] to "
                            << log_id() << ": " << result;

  if (result > 0) {
    status = Status::success;
    bytes_transferred = static_cast<size_t>(result);

#ifdef CRAFT_TCP_STREAM_HEX_DUMP_DEBUG
    size_t left = bytes_transferred;
    for (size_t i = 0; i < iovcnt && left > 0; ++i) {
      size_t n = std::min(left, iov[i].iov_len);
      log_hex_dump("write hex dump:", iov[i].iov_base, n);
      left -= n;
    }
#endif
  } else if (would_block(err)) {
    status = Status::want_write;
  } else {
    report_write_error(err);
  }
  return { status, bytes_transferred };
}

craft::ClusterIoStream::Status craft::TcpStream::shutdown() noexcept
{
  LOG_DEBUG_F("tcp_stream") << log_id() << " shutdown";
  if (::shutdown(socket_.get(), SHUT_WR)) {
    last_system_error_ = errno;
    switch (last_system_error_) {
    case ENOTCONN:
      break;
    default:
      craft::log_warn() << "Socket shutdown failed: "
                        << ::strerror(last_system_error_) << " " << log_id();
    }
    return Status::error;
  }
  return Status::success;
}

static std::optional<craft::Address> get_sockname(const craft::ClusterIoStream::NativeHandle& socket) noexcept
try {
  sockaddr_storage addr_storage {};
  socklen_t addr_len = sizeof(addr_storage);

  // Get the local endpoint address
  if (socket.getsockname(
        reinterpret_cast<sockaddr*>(&addr_storage), &addr_len)
    < 0) {
    return std::nullopt;
  }
  return craft::make_address(addr_storage, addr_len);
} catch (const std::exception& e) {
  craft::log_warn() << "Failed to get local endpoint address " << e.what();
  return std::nullopt;
}

std::optional<craft::Address> craft::TcpStream::local_address() const noexcept
{
  return local_address_;
}

std::optional<craft::Address> craft::TcpStream::remote_address() const noexcept
{
  return remote_address_;
}

std::optional<craft::Address> craft::TcpStream::obtain_local_address() const noexcept
{
  LOG_DEBUG_F("tcp_stream") << log_id() << " getsockname()";
  return get_sockname(socket_);
}

std::optional<craft::Address> craft::TcpStream::obtain_remote_address() const noexcept
try {
  sockaddr_storage addr_storage {};
  socklen_t addr_len = sizeof(addr_storage);
  LOG_DEBUG_F("tcp_stream") << log_id() << " getpeername()";
  if (socket_.getpeername(
        reinterpret_cast<sockaddr*>(&addr_storage), &addr_len)
    < 0) {
    last_system_error_ = errno;
    return std::nullopt;
  }
  return craft::make_address(addr_storage, addr_len);
} catch (const std::exception& e) {
  craft::log_warn() << "Caught exception in TcpStream::remote_address(): "
                    << e.what();
  return std::nullopt;
}

craft::ClusterIoStream::NativeHandle craft::TcpStream::native() const noexcept
{
  return socket_;
}

void craft::TcpStream::record_endpoint_addresses(const std::optional<Address>& remote) noexcept
{
  local_address_ = obtain_local_address();
  if (remote)
    remote_address_ = remote;
  else
    remote_address_ = obtain_remote_address();

  std::ostringstream ret;

  ret << '(';

  if (!local_address_.has_value())
    ret << remote_address_.value();
  else if (!remote.has_value())
    ret << local_address_.value();
  else
    ret << local_address_.value() << " <-> " << remote_address_.value();

  ret << ") fd=" << native();

  log_id_ = ret.str();
}

static int get_address_family(const craft::ClusterIoStream::NativeHandle& socket) noexcept
{
  int domain;
  socklen_t domain_len = sizeof(domain);
  if (socket.getsockopt(SOL_SOCKET, SO_DOMAIN, &domain, &domain_len) < 0) {
    craft::log_warn() << "Failed to retrieve socket address family "
                      << ::strerror(errno);
    return -1;
  }
  return domain;
}

int craft::TcpStream::protocol() const noexcept
{
  LOG_DEBUG_F("tcp_stream") << log_id() << " getsockopt()";
  return get_address_family(socket_);
}

craft::ErrorCode craft::TcpStream::last_error() const noexcept
{
  return make_system_error_code(last_system_error_);
}

//
// Acceptor
//

craft::TcpStreamAcceptor::TcpStreamAcceptor(ClusterIoStream::NativeHandle acceptor)
  : acceptor_(acceptor)
{
  assert(acceptor_.is_open());
}

craft::TcpStreamAcceptor::~TcpStreamAcceptor() noexcept
{
  craft::log_info() << "Closing acceptor fd=" << acceptor_ << " listening at "
                    << to_string(listen_address());
  if (acceptor_.close()) {
    int err = errno;
    craft::log_warn() << "Failed to close acceptor fd=" << acceptor_
                      << " with error: " << ::strerror(err);
    assert(0);
  }
}

/* Set FD_CLOEXEC for file descriptor. Return zero on success, errno on
 * failure. */
[[nodiscard]] static int set_fd_cloexec(int fd)
{
  // Close on execve()
  int flags = FD_CLOEXEC;
  if (::fcntl(fd, F_SETFD, flags) == -1) {
    int err = errno;
    craft::log_warn() << "Failed to set FD_CLOEXEC for socket: "
                      << ::strerror(err);
    return err;
  }
  return 0;
}

/* Set common options for file descriptor. Return zero on success, errno
 * on failure */
[[nodiscard]] static int set_fd_options(int fd, bool is_unix_socket = false)
{
  if (int ret = set_fd_cloexec(fd)) {
    return ret;
  }

  // Only set TCP_NODELAY for TCP sockets, not Unix sockets
  if (!is_unix_socket) {
    // Disable the Nagle algorithm (TCP_NODELAY)
    int opt = 1;
    if (::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt)) < 0) {
      int err = errno;
      craft::log_warn() << "Failed to disable Nagle algorithm: "
                        << ::strerror(err);
      return err;
    }
  }

  // Set the accepted socket to non-blocking mode
  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
    int err = errno;
    craft::log_warn() << "Failed to set socket to non-blocking mode: "
                      << ::strerror(err);
    return err;
  }
  return 0;
}

std::unique_ptr<craft::ClusterIoStream>
craft::TcpStreamAcceptor::accept() noexcept
try {
  sockaddr_storage addr_storage {};
  socklen_t addr_len = sizeof(addr_storage);

  std::unique_ptr<TcpStream> ret;
  {
    // Accept a connection
    auto accepted_fd = acceptor_.accept(
      reinterpret_cast<sockaddr*>(&addr_storage), &addr_len);
    if (!accepted_fd.is_open()) {
      craft::log_warn() << "fd=" << acceptor_ << " Failed to accept new connection: "
                        << ::strerror(errno);
      return {};
    }
    ret = std::make_unique<TcpStream>(
      accepted_fd, get_address_family(accepted_fd));
  }

  LOG_DEBUG_F("tcp_stream_acceptor")
    << "Accepted " << ret->domain_str() << " connection fd=" << ret->native();

  // Check if this is a Unix socket by examining the address family
  bool is_unix_socket = (addr_storage.ss_family == AF_UNIX);
  if (set_fd_options(ret->native().get(), is_unix_socket)) {
    return {};
  }
  ret->record_endpoint_addresses(std::nullopt);

  LOG_DEBUG_F("tcp_stream_factory")
    << "Accepted " << ret->domain_str() << " connection ("
    << to_string(ret->local_address()) << " <-- "
    << to_string(ret->remote_address()) << ") fd=" << ret->native();

  return ret;
} catch (const std::exception& e) {
  craft::log_warn() << "Got an exception while accepting a new connection: "
                    << e.what();
  return {};
}

std::optional<craft::Address>
craft::TcpStreamAcceptor::listen_address() const noexcept
{
  return get_sockname(acceptor_);
}

craft::ClusterIoStream::NativeHandle
craft::TcpStreamAcceptor::native() const noexcept
{
  return acceptor_;
}

int craft::TcpStreamAcceptor::protocol() const noexcept
{
  return get_address_family(acceptor_);
}

//
// Factory
//

craft::TcpStreamFactory::TcpStreamFactory() { }

craft::TcpStreamFactory::~TcpStreamFactory() noexcept { }

[[nodiscard]] static int bind_to_address(const craft::Address& address, int fd)
{
  if (address.type() == craft::Address::Type::unix_socket) {
    // Unix socket binding
    sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    std::string path_str = address.path().string();

    if (path_str.length() >= sizeof(addr.sun_path)) {
      craft::log_error() << "Unix socket path too long: " << path_str;
      return ENAMETOOLONG;
    }

    std::strncpy(addr.sun_path, path_str.c_str(), sizeof(addr.sun_path) - 1);
    addr.sun_path[sizeof(addr.sun_path) - 1] = '\0';

    // Remove existing socket file if it exists
    ::unlink(path_str.c_str());

    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
      int err = errno;
      craft::log_error() << "Failed to bind Unix socket: " << ::strerror(err);
      return err;
    }
  } else {
    // Network socket binding (IPv4 or IPv6)
    int domain = (address.ip().is_v6()) ? AF_INET6 : AF_INET;

    if (domain == AF_INET) {
      sockaddr_in addr {};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(address.port());
      if (::inet_pton(AF_INET, address.ip().to_string().c_str(), &addr.sin_addr)
        <= 0) {
        craft::log_error() << "Invalid IP address: " << address.ip().to_string();
        return EINVAL;
      }

      if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        int err = errno;
        craft::log_error() << "Failed to bind " << ::strerror(err);
        return err;
      }
    } else { // IPv6
      sockaddr_in6 addr {};
      addr.sin6_family = AF_INET6;
      addr.sin6_port = htons(address.port());
      if (::inet_pton(AF_INET6, address.ip().to_string().c_str(), &addr.sin6_addr)
        <= 0) {
        craft::log_error() << "Invalid IPv6 address: "
                           << address.ip().to_string();
        return EINVAL;
      }

      if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        int err = errno;
        craft::log_error() << "Failed to bind IPv6 address: " << ::strerror(err);
        return err;
      }
    }
  }
  return 0;
}

std::unique_ptr<craft::ClusterIoStreamAcceptor> craft::TcpStreamFactory::listen(
  const Address& address) noexcept
try {

  int domain;
  if (address.type() == Address::Type::unix_socket) {
    domain = AF_UNIX;
  } else {
    domain = (address.ip().is_v6()) ? AF_INET6 : AF_INET;
  }

  std::unique_ptr<TcpStreamAcceptor> ret;
  {
    // Create a socket
    ClusterIoStream::NativeHandle fd(domain, SOCK_STREAM, 0);
    if (!fd.is_open()) {
      craft::log_error() << "Failed to create socket";
      return {};
    }
    ret = std::make_unique<TcpStreamAcceptor>(fd);
  }

  LOG_DEBUG_F("tcp_stream_factory") << "Opened listener fd=" << ret->native();

  if (set_fd_cloexec(ret->native().get())) {
    return {};
  }

  // Allow address reuse (only for network sockets)
  if (address.type() == Address::Type::network) {
    int opt = 1;
    if (::setsockopt(ret->native().get(), SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt))
      < 0) {
      int err = errno;
      craft::log_error() << "Failed to reuse socket fd=" << ret->native() << ": " << ::strerror(err);
      return {};
    }
  }

  if (bind_to_address(address, ret->native().get())) {
    craft::log_error() << "Failed to bind fd=" << ret->native() << " to address '" << address
                       << "': " << ::strerror(errno);
    return {};
  }

  // Start listening for connections
  if (::listen(ret->native().get(), SOMAXCONN) < 0) {
    craft::log_error() << "Failed to listen at " << address << " on socket fd=" << ret->native().get() << ": " << ::strerror(errno);
    return {};
  }

  return ret;
} catch (const std::exception& e) {
  craft::log_warn() << "Could not listen at address '" << address << "' "
                    << e.what();
  return {};
}

std::unique_ptr<craft::ClusterIoStream> craft::TcpStreamFactory::connect(
  const Address& address,
  const std::optional<const Address>& bind_address) noexcept
try {
  // Validate that bind_address type matches target address type
  if (bind_address.has_value()) {
    if (address.type() != bind_address->type()) {
      craft::log_error() << "Cannot bind " << bind_address->type()
                         << " address when connecting to " << address.type()
                         << " address";
      return {};
    }
  }

  int domain;
  if (address.type() == Address::Type::unix_socket) {
    domain = AF_UNIX;
  } else {
    domain = (address.ip().is_v6()) ? AF_INET6 : AF_INET;
  }

  std::unique_ptr<TcpStream> ret;
  {
    // Create a socket
    ClusterIoStream::NativeHandle fd(domain, SOCK_STREAM, 0);
    if (!fd.is_open()) {
      craft::log_error() << "Failed to create " << domain_to_str(domain)
                         << " socket: " << ::strerror(errno);
      return {};
    }
    ret = std::make_unique<TcpStream>(fd, domain);
  }

  LOG_DEBUG_F("tcp_stream_factory")
    << "Opened socket fd=" << ret->native() << " for connecting to " << address;

  bool is_unix_socket = (address.type() == Address::Type::unix_socket);
  if (set_fd_options(ret->native().get(), is_unix_socket)) {
    return {};
  }

  // Bind the socket to bind_address if provided
  if (bind_address.has_value()) {
    const Address& bind_addr = bind_address.value();
    if (bind_to_address(bind_addr, ret->native().get())) {
      return {};
    }
  }

  // Prepare the address structure for connecting
  if (address.type() == Address::Type::unix_socket) {
    // Unix socket connection
    sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    std::string path_str = address.path().string();

    if (path_str.length() >= sizeof(addr.sun_path)) {
      craft::log_error() << "Unix socket path too long: " << path_str;
      return {};
    }

    std::strncpy(addr.sun_path, path_str.c_str(), sizeof(addr.sun_path) - 1);
    addr.sun_path[sizeof(addr.sun_path) - 1] = '\0';

    // Attempt to connect
    if (::connect(
          ret->native().get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr))
        < 0
      && errno != EINPROGRESS) {
      craft::log_warn() << "Failed to connect to Unix socket '" << addr.sun_path
                        << "': " << ::strerror(errno);
      return {};
    }
  } else if (domain == AF_INET) {
    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(address.port());
    if (::inet_pton(AF_INET, address.ip().to_string().c_str(), &addr.sin_addr)
      <= 0) {
      craft::log_error() << "Invalid IPv4 address: "
                         << address.ip().to_string();
      return {};
    }

    // Attempt to connect
    if (::connect(
          ret->native().get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr))
        < 0
      && errno != EINPROGRESS) {
      craft::log_warn() << "Failed to connect to IPv4 address: "
                        << ::strerror(errno);
      return {};
    }
  } else { // IPv6
    sockaddr_in6 addr {};
    addr.sin6_family = AF_INET6;
    addr.sin6_port = htons(address.port());
    if (::inet_pton(AF_INET6, address.ip().to_string().c_str(), &addr.sin6_addr)
      <= 0) {
      craft::log_error() << "Invalid IPv6 address: "
                         << address.ip().to_string();
      return {};
    }

    // Attempt to connect
    if (::connect(
          ret->native().get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr))
        < 0
      && errno != EINPROGRESS) {
      craft::log_warn() << "Failed to connect to IPv6 address: "
                        << ::strerror(errno);
      return {};
    }
  }
  ret->record_endpoint_addresses(address);

  LOG_DEBUG_F("tcp_stream_factory")
    << "Opened " << ret->domain_str() << " client connection ("
    << to_string(ret->local_address()) << " --> "
    << to_string(ret->remote_address()) << ") fd=" << ret->native();
  assert(ret->remote_address().value() == address);

  return ret;
} catch (const std::exception& e) {
  craft::log_warn() << "Could not connect socket " << e.what();
  return {};
}

const char* craft::TcpStream::scheme() const noexcept
{
  switch (domain_) {
    case AF_UNIX:
      return "unix";
    case AF_INET:
    case AF_INET6:
      return "tcp";
    default:
      return "unknown";
  }
}

const std::string craft::TcpStream::domain_str() const noexcept
{
  return domain_to_str(domain_);
}
