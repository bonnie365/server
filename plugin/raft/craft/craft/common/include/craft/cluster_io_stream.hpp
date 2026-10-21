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

#ifndef CRAFT_CLUSTER_IO_STREAM_HPP
#define CRAFT_CLUSTER_IO_STREAM_HPP

#include "address.hpp"
#include "const_buffer_sequence.hpp"
#include "error_code.hpp"
#include "streambuf.hpp"

#include <cstddef>
#include <iosfwd>
#include <memory>
#include <optional>

namespace craft {

class MutableBuffer;

/** An abstract interface to represent IO stream in the cluster.
 *
 * IO stream can be a TCP connection or local stream socket.
 * The ClusterIoStream interface will expose platform native
 * socket descriptor (e.g. file descriptor on *NIX), which will
 * be used by ClusterIoService reactor.
 *
 * The implementation must ensure that the file descriptor
 * is put in non-blocking mode.
 */
class ClusterIoStream {
public:
  /** Status enumeration from operations. */
  enum class Status {
    /** Operation succssful */
    success,
    /** Wait until the stream becomes readable and repeat the operation. */
    want_read,
    /** Wait until the stream becomes writable and repeat the operation. */
    want_write,
    /** Remote peer closed the connection. */
    eof,
    /** Error, the stream must be closed. */
    error,
  };
  /** Destructor */
  virtual ~ClusterIoStream() noexcept = default;
  /** On the first call, initiate a client side handshake after the stream
   * has become connected. Call repeatedly until return success, eof or error.
   */
  virtual Status client_handshake() noexcept = 0;
  /** On the first call, initiate a server side hanshake after the stream
   * has been accepted. Call repeatedly until returns success, eof or error.
   */
  virtual Status server_handshake() noexcept = 0;
  /** Result from IO operation. */
  struct Result {
    Status status{Status::success};
    size_t bytes_transferred{0};
  };
  /** Read from the stream into MutableBuffer */
  virtual Result read(MutableBuffer& buffer) noexcept = 0;
  /** Read from the stream into Streambuf.
   * @param buf Streambuf object to be used as an input stream
   */
  virtual Result read(Streambuf& buffer) noexcept = 0;
  /** Write to the stream.
   * On success, bytes_transferred may be less than buffer.size().
   */
  virtual Result write(const ConstBuffer& buffer) noexcept = 0;
  /** Write to the stream.
   * On success, bytes_transferred may be less than buffer.size().
   * The caller must consume bytes_transferred from the sequence and
   * call write() again with the rest.
   */
  virtual Result write(const ConstBufferSequence& buffer) noexcept = 0;

  /** Shut down the stream for writing. */
  virtual Status shutdown() noexcept = 0;

  /** Get address corresponding to local endpoint of the stream.
   * Throws if the address cannot be obtained.
   * @return Address
   */
  virtual std::optional<Address> local_address() const noexcept = 0;
  /** Get address corresponding to remote endpoint of the stream.
   * Throws if the address cannot be obtained.
   * @return Address
   */
  virtual std::optional<Address> remote_address() const noexcept = 0;

  class NativeHandle
  {
  public:
    explicit NativeHandle(int fd) : fd_(fd) {}
    NativeHandle(int domain, int type, int protocol): fd_(::socket(domain, type, protocol)) {}
    int get() { return fd_;  }
    bool is_open() const { return fd_ >= 0; }
    int close() {
      if (!is_open())
        return 0;
      int const ret = ::close(fd_);
      fd_ = -1; // regardless of ret
      return ret;
    }
    int getsockname(struct sockaddr* addr, socklen_t* addrlen) const noexcept
    {
      return ::getsockname(fd_, addr, addrlen);
    }
    int getpeername(struct sockaddr* addr, socklen_t* addrlen) const noexcept
    {
      return ::getpeername(fd_, addr, addrlen);
    }
    int getsockopt(int level, int optname, void* optval, socklen_t* optlen) const noexcept
    {
      return ::getsockopt(fd_, level, optname, optval, optlen);
    }
    NativeHandle accept(struct sockaddr* addr, socklen_t* addrlen) {
      return NativeHandle(::accept(fd_, addr, addrlen));
    }
    void print(std::ostream& os) const { os << fd_; }

  private:
    int fd_;
  };

  virtual NativeHandle native() const noexcept = 0;
  /** Return protocol identifier.
   * TODO: Maybe should be address_family()
   */
  virtual int protocol() const noexcept = 0;

  /** Return error number corresponding to last encountered system error.  */
  virtual ErrorCode last_error() const noexcept = 0;

  /** Return connection scheme (tcp, ssl) */
  virtual const char* scheme() const noexcept = 0;

  /** Log ID to link different objects together */
  virtual const std::string& log_id() const noexcept = 0;
};

/** Output stream insertion operator overload for ClusterIoStream::Status */
std::ostream& operator<<(std::ostream&, ClusterIoStream::Status);

class ClusterIoStreamAcceptor {
public:
  virtual ~ClusterIoStreamAcceptor() noexcept = default;
  /** Return the address acceptor is listening to. */
  virtual std::optional<Address> listen_address() const noexcept = 0;
  /** Call accept(). Return pointer to accepted ClusterIoStream or
   * nullptr if accept failed.
   */
  virtual std::unique_ptr<ClusterIoStream> accept() noexcept = 0;
  virtual ClusterIoStream::NativeHandle native() const noexcept = 0;
  virtual int protocol() const noexcept = 0;
};

class ClusterIoStreamFactory {
public:
  virtual ~ClusterIoStreamFactory() noexcept = default;
  /** Start listening connections on address. Return acceptor object.  */
  virtual std::unique_ptr<ClusterIoStreamAcceptor> listen(
    const Address& address) noexcept = 0;
  /** Initiate connection to address. The implementation must put the
   * underlying NativeHandle into non-blocking mode and call connect.
   * @param address Address to initiate the connection to.
   * @param bind_address Optional bind_address to bind socket to. */
  virtual std::unique_ptr<ClusterIoStream> connect(const Address& address,
    const std::optional<const Address>& bind_address) noexcept = 0;
};

static inline std::ostream&
operator<<(std::ostream& os, const ClusterIoStream::NativeHandle& h)
{
  h.print(os);
  return os;
}

} /* namespace craft */

#endif /* CRAFT_CLUSTER_IO_STREAM_HPP */
