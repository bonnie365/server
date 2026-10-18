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

#ifndef CRAFT_TCP_STREAM_HPP
#define CRAFT_TCP_STREAM_HPP

#include "craft/cluster_io_stream.hpp"

#include <string_view>

namespace craft {

/** TcpStream class implementing ClusterIoStream interface. */
class TcpStream : public ClusterIoStream {
public:
  explicit TcpStream(NativeHandle socket, int domain);
  ~TcpStream() noexcept override;

  /** Initiate client-side handshake. */
  Status client_handshake() noexcept override;

  /** Initiate server-side handshake. */
  Status server_handshake() noexcept override;

  /** Read data from the stream. */
  Result read(MutableBuffer& buffer) noexcept override;

  Result read(Streambuf& buf) noexcept override;

  /** Write data to the stream. */
  Result write(const ConstBuffer& buffer) noexcept override;
  /** Maximum number of buffers sent in one write(ConstBufferSequence). */
  static constexpr size_t max_write_buffers = 128;
  /** Write data to the stream.
   * At most max_write_buffers buffers are sent. The caller writes the rest.
   */
  Result write(const ConstBufferSequence& buffer) noexcept override;

  Status shutdown() noexcept override;

  /** Get address of the local endpoint of the stream.
   * Return std::nullopt if the address cannot be retrieved.
   */
  std::optional<Address> local_address() const noexcept override;
  /** Get address of the remote endpoint of the stream.
   * Return std::nullopt if the address cannot be retrieved.
   */
  std::optional<Address> remote_address() const noexcept override;
  /** Get the native handle of the stream. */
  ClusterIoStream::NativeHandle native() const noexcept override;
  /** Get the protocol of the stream. TODO: Should be address_family() */
  int protocol() const noexcept override;
  ErrorCode last_error() const noexcept override;
  const std::string& log_id() const noexcept override { return log_id_; }
  /** Save local/remote endpoints addresses after connection is established */
  void record_endpoint_addresses(const std::optional<Address>& remote) noexcept;
  /** string representation of the socket domain */
  const std::string domain_str() const noexcept;
  /* Return tcp scheme */
  const char* scheme() const noexcept override;
private:
  std::optional<Address> obtain_local_address() const noexcept;
  std::optional<Address> obtain_remote_address() const noexcept;
  void report_read_error(int error);
  void report_write_error(int error);
  ClusterIoStream::NativeHandle socket_;
  std::optional<Address> local_address_;
  std::optional<Address> remote_address_;
  std::string log_id_;
  mutable int last_system_error_;
  int domain_;
};

/** TcpStreamAcceptor class implementing ClusterIoStreamAcceptor interface. */
class TcpStreamAcceptor : public ClusterIoStreamAcceptor {
public:
  explicit TcpStreamAcceptor(ClusterIoStream::NativeHandle acceptor);
  ~TcpStreamAcceptor() noexcept override;
  /** Get listen address. Return std::nullopt */
  std::optional<Address> listen_address() const noexcept override;
  std::unique_ptr<craft::ClusterIoStream> accept() noexcept override;
  /** Get the native handle of the acceptor. */
  ClusterIoStream::NativeHandle native() const noexcept override;
  int protocol() const noexcept override;
private:
  ClusterIoStream::NativeHandle acceptor_;
};

/** TcpStreamFactory class implementing ClusterIoStreamFactory interface. */
class TcpStreamFactory : public ClusterIoStreamFactory {
public:
  explicit TcpStreamFactory();
  ~TcpStreamFactory() noexcept override;

  /** Start listening for connections on the given address. */
  std::unique_ptr<ClusterIoStreamAcceptor> listen(
    const Address& address) noexcept override;

  /** Initiate a connection to the given address. */
  std::unique_ptr<ClusterIoStream> connect(const Address& address,
    const std::optional<const Address>& bind_address
    = std::nullopt) noexcept override;
};
} /* namespace craft */

#endif // CRAFT_TCP_STREAM_HPP
