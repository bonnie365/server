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

#ifndef RAFT_TLS_STREAM_H
#define RAFT_TLS_STREAM_H

#include "my_global.h"
#include "craft/cluster_io_stream.hpp"
#include <mysql/plugin_raft_replication.h>

extern rrp_handler_t* server_handlers;

typedef craft::ClusterIoStream::NativeHandle NativeHandle;

class Raft_tls_stream : public craft::ClusterIoStream
{
public:
  struct Impl;
  explicit Raft_tls_stream(std::unique_ptr<Impl>,
                           const std::optional<craft::Address>& remote_addr);
  ~Raft_tls_stream() override;

  Status client_handshake() noexcept override;
  Status server_handshake() noexcept override;
  Result read(craft::MutableBuffer &buffer) noexcept override;
  Result read(craft::Streambuf &buffer) noexcept override;
  Result write(const craft::ConstBuffer &buffer) noexcept override;
  Result write(const craft::ConstBufferSequence &buffer) noexcept override;
  Status shutdown() noexcept override;
  std::optional<craft::Address> local_address() const noexcept override;
  std::optional<craft::Address> remote_address() const noexcept override;
  const std::string &log_id() const noexcept override { return log_id_; }
  NativeHandle native() const noexcept override;
  int protocol() const noexcept override;
  craft::ErrorCode last_error() const noexcept override;
  const char* scheme() const noexcept override { return "ssl"; }

private:
  void register_socket() noexcept;
  /* No deregister_socket() counterpart: mysql_socket_close() releases the
     PSI socket instrumentation (calls destroy_socket() on m_psi) itself. */
  std::optional<craft::Address> obtain_local_address() const noexcept;
  std::optional<craft::Address> obtain_remote_address() const noexcept;
  /** Save local/remote endpoints addresses after connection is established */
  void record_endpoint_addresses(const std::optional<craft::Address>& remote) noexcept;
  /** Clear the error status before next operation. */
  void clear_error() noexcept;
  /* Take in result from SSL operation, construct error information */
  Status ssl_op(int result, const char *op = "unknown") noexcept;
  Result do_ssl_read(char*, size_t) noexcept;
  Result do_ssl_write(const char*, size_t) noexcept;
  /* Notify SSL info */
  void notify_SSL_info() noexcept;
  std::unique_ptr<Impl> m_impl;
  std::optional<craft::Address> local_address_;
  std::optional<craft::Address> remote_address_;
  std::string log_id_;
  bool m_handshake_complete{false};
  mutable craft::ErrorCode m_last_error{};
};

class Raft_tls_acceptor : public craft::ClusterIoStreamAcceptor
{
public:
  struct Impl;
  explicit Raft_tls_acceptor(std::unique_ptr<Impl>);
  ~Raft_tls_acceptor() override;

  std::optional<craft::Address> listen_address() const noexcept override;
  std::unique_ptr<craft::ClusterIoStream> accept() noexcept override;
  NativeHandle native() const noexcept override;
  int protocol() const noexcept override;

private:
  std::unique_ptr<Impl> m_impl;
};

class Raft_tls_factory : public craft::ClusterIoStreamFactory
{
  public:
  Raft_tls_factory();
  ~Raft_tls_factory() override;

  std::unique_ptr<craft::ClusterIoStreamAcceptor>
  listen(const craft::Address &address) noexcept override;
  std::unique_ptr<craft::ClusterIoStream>
  connect(const craft::Address &address,
          const std::optional<const craft::Address> &bind_address) noexcept override;

private:
  std::unique_ptr<craft::ClusterIoStreamFactory> m_factory;
};

/** Return factory for cluster connections. By default this returns
 * Raft_tls_factory, but can be changed to other implementation for
 * troubleshooting.
 */
craft::ClusterIoStreamFactory& get_raft_stream_factory();

/* Have_ssl values */
typedef enum enum_raft_have_ssl
{
  RAFT_HAVE_SSL_NO,
  RAFT_HAVE_SSL_YES,
  RAFT_HAVE_SSL_DISABLED,
} raft_have_ssl_t;

#endif /* RAFT_TLS_STREAM_H */
