/*
 * Copyright (C) 2025 MariaDB plc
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
#include "craft/variant_socket.hpp"

#include "craft/const_buffer_sequence.hpp"
#include "craft/logger.hpp"
#include "craft/mutable_buffer.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/local/stream_protocol.hpp>

#include <boost/test/unit_test.hpp>

#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <numeric>
#include "craft/filesystem.hpp"

namespace {

boost::asio::ip::tcp protocol_from_system_type(int domain)
{
  if (domain == AF_INET) {
    return boost::asio::ip::tcp::v4(); // IPv4 protocol
  } else if (domain == AF_INET6) {
    return boost::asio::ip::tcp::v6(); // IPv6 protocol
  } else {
    throw std::runtime_error("Unsupported protocol type");
  }
}

struct TcpStreamFixture {
  boost::asio::io_context io {};
  craft::TcpStreamFactory factory {};

  struct Acceptor {
    std::unique_ptr<craft::ClusterIoStreamAcceptor> acceptor;
    craft::VariantAcceptor asio_acceptor;

    Acceptor(boost::asio::io_context& io, craft::TcpStreamFactory& factory)
      : acceptor { factory.listen({ "127.0.0.1", 0 }) }
      , asio_acceptor { io }
    {
      asio_acceptor.assign(
        protocol_from_system_type(acceptor->protocol()), acceptor->native().get());
    }
    ~Acceptor() { asio_acceptor.release(); }
    craft::Address listen_address() const
    {
      return acceptor->listen_address().value();
    }
  } acceptor { io, factory };

  struct Connection {
    std::unique_ptr<craft::ClusterIoStream> stream;
    craft::VariantSocket socket;
    Connection(boost::asio::io_context& io)
      : stream {}
      , socket { io }
    {
    }
    void assign(std::unique_ptr<craft::ClusterIoStream> st)
    {
      stream = std::move(st);
      socket.assign(
        protocol_from_system_type(stream->protocol()), stream->native().get());
    }
    ~Connection()
    {
      if (socket.is_open()) {
        socket.release();
      }
    }
  };

  Connection local_endpoint { io };
  Connection remote_endpoint { io };

  void connect_endpoints()
  {
    /** Async connect is done from factory.connect() */
    local_endpoint.assign(factory.connect(acceptor.listen_address()));
    size_t called = 0;
    /* Acceptor side */
    std::unique_ptr<craft::ClusterIoStream> accepted_conn;
    acceptor.asio_acceptor.async_wait(acceptor.asio_acceptor.wait_read,
      [this, &accepted_conn, &called](const auto& ec) {
        if (ec) {
          craft::log_error()
            << "Error waiting acceptor to become readable: " << ec;
          return;
        }
        remote_endpoint.assign(acceptor.acceptor->accept());
        ++called;
      });
    run_one();
    BOOST_REQUIRE_EQUAL(called, 1);
    acceptor.asio_acceptor.cancel();

    local_endpoint.socket.async_wait(
      local_endpoint.socket.wait_write, [this, &called](const auto& ec) {
        if (ec) {
          craft::log_error()
            << "Error waiting socket to become writable: " << ec;
          return;
        }
        ++called;
      });
    run_one();
    BOOST_REQUIRE_EQUAL(called, 2);
    BOOST_REQUIRE_EQUAL(local_endpoint.stream->remote_address().value(),
      acceptor.acceptor->listen_address().value());
    BOOST_REQUIRE_EQUAL(local_endpoint.stream->local_address().value(),
      remote_endpoint.stream->remote_address().value());
    BOOST_REQUIRE_EQUAL(local_endpoint.stream->remote_address().value(),
      remote_endpoint.stream->local_address().value());
  }
  /* Convenience method to run io once. It is too easy to forget restart()... */
  void run_one()
  {
    io.restart();
    io.run_one();
  }

  std::shared_ptr<const craft::Buffer> make_buffer(size_t size)
  {
    auto ret = std::make_shared<craft::Buffer>();
    ret->resize(size);
    std::iota(ret->data(), ret->data() + ret->size(), 0);
    return ret;
  }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(tcp_stream_listen, TcpStreamFixture) { }

BOOST_FIXTURE_TEST_CASE(tcp_stream_connect, TcpStreamFixture)
{
  connect_endpoints();
}

BOOST_FIXTURE_TEST_CASE(tcp_stream_send_receive, TcpStreamFixture)
{
  connect_endpoints();
  auto buf = make_buffer(16);
  craft::ConstBufferSequence cbs;
  cbs.append(*buf);

  size_t count = 0;
  local_endpoint.socket.async_wait(
    local_endpoint.socket.wait_write, [this, &cbs, &count](const auto& ec) {
      if (ec) {
        craft::log_error() << "Wait for write failed " << ec;
        return;
      }
      auto result = local_endpoint.stream->write(cbs);
      BOOST_REQUIRE_EQUAL(result.status, craft::TcpStream::Status::success);
      BOOST_REQUIRE_EQUAL(result.bytes_transferred, 16); /* It should all fit*/
      cbs.consume(result.bytes_transferred);
      ++count;
    });
  run_one();
  BOOST_REQUIRE_EQUAL(count, 1);
  BOOST_REQUIRE_EQUAL(cbs.size(), 0); /* All sent */

  craft::Buffer recv_buf;
  recv_buf.resize(16);
  craft::MutableBuffer mb { recv_buf, 0 };
  remote_endpoint.socket.async_wait(
    remote_endpoint.socket.wait_read, [this, &mb, &count](const auto& ec) {
      if (ec) {
        craft::log_error() << "Wait for read failed " << ec;
      }
      auto result = remote_endpoint.stream->read(mb);
      BOOST_REQUIRE_EQUAL(result.status, craft::TcpStream::Status::success);
      BOOST_REQUIRE_EQUAL(result.bytes_transferred, 16);
      ++count;
    });
  run_one();
  BOOST_REQUIRE_EQUAL(count, 2);
}

BOOST_FIXTURE_TEST_CASE(tcp_stream_shutdown, TcpStreamFixture)
{
  connect_endpoints();
  auto status = local_endpoint.stream->shutdown();
  BOOST_REQUIRE_EQUAL(status, craft::TcpStream::Status::success);

  size_t count = 0;
  remote_endpoint.socket.async_wait(
    remote_endpoint.socket.wait_read, [this, &count](const auto& ec) {
      if (ec) {
        craft::log_info() << "Async wait for read failed " << ec;
        return;
      }
      craft::Buffer recv_buf;
      recv_buf.resize(16);
      craft::MutableBuffer mb { recv_buf, 0 };
      auto result = remote_endpoint.stream->read(mb);
      BOOST_REQUIRE_EQUAL(result.status, craft::TcpStream::Status::eof);
      BOOST_REQUIRE_EQUAL(result.bytes_transferred, 0);
      ++count;
    });
  run_one();
  BOOST_REQUIRE_EQUAL(count, 1);
}

// Unix Socket Test Fixture
struct UnixSocketStreamFixture {
  boost::asio::io_context io {};
  craft::TcpStreamFactory factory {};
  craft::fs::path socket_path;

  UnixSocketStreamFixture()
    : socket_path(craft::fs::temp_directory_path() / "test_unix_socket")
  {
    // Clean up any existing socket file
    craft::fs::remove(socket_path);
  }

  ~UnixSocketStreamFixture() {
    // Clean up socket file
    craft::fs::remove(socket_path);
  }

  struct UnixAcceptor {
    std::unique_ptr<craft::ClusterIoStreamAcceptor> acceptor;
    craft::VariantAcceptor asio_acceptor;

    UnixAcceptor(boost::asio::io_context& io, craft::TcpStreamFactory& factory,
                 const craft::fs::path& path)
      : acceptor { factory.listen(craft::Address(path)) }
      , asio_acceptor { io }
    {
      if (!acceptor) {
        throw std::runtime_error("Failed to create Unix socket acceptor");
      }
      asio_acceptor.assign(boost::asio::local::stream_protocol(), acceptor->native().get());
    }
    ~UnixAcceptor() {
      if (asio_acceptor.is_open()) {
        asio_acceptor.release();
      }
    }
    craft::Address listen_address() const
    {
      auto addr = acceptor->listen_address();
      if (!addr) {
        throw std::runtime_error("Failed to get listen address");
      }
      return *addr;
    }
  };

  struct UnixConnection {
    std::unique_ptr<craft::ClusterIoStream> stream;
    craft::VariantSocket socket;

    UnixConnection(boost::asio::io_context& io)
      : stream {}
      , socket { io }
    {
    }

    void assign(std::unique_ptr<craft::ClusterIoStream> st)
    {
      stream = std::move(st);
      socket.assign(boost::asio::local::stream_protocol(), stream->native().get());
    }

    ~UnixConnection()
    {
      if (socket.is_open()) {
        socket.release();
      }
    }
  };

  std::unique_ptr<UnixAcceptor> acceptor;
  UnixConnection local_endpoint { io };
  UnixConnection remote_endpoint { io };

  void create_acceptor() {
    acceptor = std::make_unique<UnixAcceptor>(io, factory, socket_path);
  }

  void connect_endpoints()
  {
    create_acceptor();

    // Connect from factory
    local_endpoint.assign(factory.connect(acceptor->listen_address()));
    if (!local_endpoint.stream) {
      throw std::runtime_error("Failed to create client connection");
    }

    size_t called = 0;
    // Acceptor side
    acceptor->asio_acceptor.async_wait(acceptor->asio_acceptor.wait_read,
      [this, &called](const auto& ec) {
        if (ec) {
          craft::log_error()
            << "Error waiting acceptor to become readable: " << ec;
          return;
        }
        remote_endpoint.assign(acceptor->acceptor->accept());
        ++called;
      });
    run_one();
    BOOST_REQUIRE_EQUAL(called, 1);
    acceptor->asio_acceptor.cancel();

    local_endpoint.socket.async_wait(
      local_endpoint.socket.wait_write, [this, &called](const auto& ec) {
        if (ec) {
          craft::log_error()
            << "Error waiting socket to become writable: " << ec;
          return;
        }
        ++called;
      });
    run_one();
    BOOST_REQUIRE_EQUAL(called, 2);

    // Verify addresses
    BOOST_REQUIRE(local_endpoint.stream->local_address().has_value());
    BOOST_REQUIRE(local_endpoint.stream->remote_address().has_value());
    BOOST_REQUIRE(remote_endpoint.stream->local_address().has_value());
    BOOST_REQUIRE(remote_endpoint.stream->remote_address().has_value());
  }

  void run_one()
  {
    io.restart();
    io.run_one();
  }

  std::shared_ptr<const craft::Buffer> make_buffer(size_t size)
  {
    auto ret = std::make_shared<craft::Buffer>();
    ret->resize(size);
    std::iota(ret->data(), ret->data() + ret->size(), 0);
    return ret;
  }
};


BOOST_FIXTURE_TEST_CASE(unix_socket_stream_listen, UnixSocketStreamFixture)
{
  create_acceptor();
  BOOST_REQUIRE(acceptor);
  auto addr = acceptor->listen_address();
  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE_EQUAL(addr.path(), socket_path);
}

BOOST_FIXTURE_TEST_CASE(unix_socket_stream_connect, UnixSocketStreamFixture)
{
  connect_endpoints();

  // Verify connection addresses
  auto local_addr = local_endpoint.stream->local_address();
  auto remote_addr = local_endpoint.stream->remote_address();

  BOOST_REQUIRE(local_addr.has_value());
  BOOST_REQUIRE(remote_addr.has_value());
  BOOST_REQUIRE_EQUAL(remote_addr->type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE_EQUAL(remote_addr->path(), socket_path);
}

BOOST_FIXTURE_TEST_CASE(unix_socket_stream_send_receive, UnixSocketStreamFixture)
{
  connect_endpoints();

  // Test data transfer with simpler approach
  craft::Buffer send_buf;
  send_buf.resize(8);
  for (size_t i = 0; i < 8; ++i) {
    send_buf[i] = static_cast<craft::Byte>(i + 1); // Use 1-8 instead of 0-7 to avoid confusion with zero-initialized data
  }

  craft::ConstBufferSequence cbs;
  cbs.append(send_buf);

  // Write data synchronously first to check if the issue is with async operations
  auto write_result = local_endpoint.stream->write(cbs);
  BOOST_REQUIRE_EQUAL(write_result.status, craft::TcpStream::Status::success);
  BOOST_REQUIRE_EQUAL(write_result.bytes_transferred, 8);

  // Read data synchronously
  craft::Buffer recv_buf;
  recv_buf.resize(8);
  craft::MutableBuffer mb { recv_buf, 0 };
  auto read_result = remote_endpoint.stream->read(mb);
  BOOST_REQUIRE_EQUAL(read_result.status, craft::TcpStream::Status::success);
  BOOST_REQUIRE_EQUAL(read_result.bytes_transferred, 8);

  // Verify data integrity
  for (size_t i = 0; i < 8; ++i) {
    BOOST_REQUIRE_EQUAL(recv_buf[i], static_cast<uint8_t>(i + 1));
  }
}

/* Small buffers on both sides of one buffer larger than the socket send
 * buffer, with more small buffers than one write() takes. Partial writes
 * end inside buffers and resume from the consumed offset. */
BOOST_FIXTURE_TEST_CASE(
  unix_socket_stream_write_buffer_sequence, UnixSocketStreamFixture)
{
  connect_endpoints();

  const size_t small_count = 2 * craft::TcpStream::max_write_buffers;
  const size_t small_size = 3;
  const size_t large_size = 4 * 1024 * 1024;
  craft::Buffer data;
  data.resize(2 * small_count * small_size + large_size);
  for (size_t i = 0; i < data.size(); ++i) {
    data[i] = static_cast<craft::Byte>(i * 7 + i / 256);
  }

  craft::ConstBufferSequence cbs;
  const craft::Byte* p = data.data();
  for (size_t i = 0; i < small_count; ++i, p += small_size) {
    cbs.append({ p, small_size });
  }
  cbs.append({ p, large_size });
  p += large_size;
  for (size_t i = 0; i < small_count; ++i, p += small_size) {
    cbs.append({ p, small_size });
  }

  craft::Buffer recv_buf;
  recv_buf.resize(data.size());
  size_t received = 0;
  size_t writes = 0;
  for (size_t round = 0; received < data.size(); ++round) {
    BOOST_REQUIRE(round < 1000000);
    if (cbs.size() > 0) {
      auto result = local_endpoint.stream->write(cbs);
      if (result.status == craft::TcpStream::Status::success) {
        if (writes++ == 0) {
          /* The first write stops at the buffer limit. */
          BOOST_REQUIRE_EQUAL(result.bytes_transferred,
            craft::TcpStream::max_write_buffers * small_size);
        }
        cbs.consume(result.bytes_transferred);
      } else {
        BOOST_REQUIRE(result.status == craft::TcpStream::Status::want_write);
      }
    }
    craft::MutableBuffer mb { recv_buf, received };
    auto result = remote_endpoint.stream->read(mb);
    if (result.status == craft::TcpStream::Status::success) {
      received += result.bytes_transferred;
    } else {
      BOOST_REQUIRE(result.status == craft::TcpStream::Status::want_read);
    }
  }
  BOOST_REQUIRE_EQUAL(cbs.size(), 0);
  BOOST_REQUIRE(
    std::equal(data.data(), data.data() + data.size(), recv_buf.data()));
}

/* A write to a socket whose peer is closed fails with EPIPE. */
BOOST_AUTO_TEST_CASE(tcp_stream_write_buffer_sequence_peer_closed)
{
  int fds[2];
  BOOST_REQUIRE_EQUAL(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  BOOST_REQUIRE_EQUAL(::fcntl(fds[0], F_SETFL, O_NONBLOCK), 0);
  craft::TcpStream stream{
    craft::ClusterIoStream::NativeHandle(fds[0]), AF_UNIX};
  ::close(fds[1]);

  const craft::Byte data[] = { 1, 2, 3 };
  craft::ConstBufferSequence cbs;
  cbs.append({ data, sizeof(data) });
  cbs.append({ data, sizeof(data) });
  auto result = stream.write(cbs);
  BOOST_REQUIRE(result.status == craft::TcpStream::Status::error);
  BOOST_REQUIRE_EQUAL(result.bytes_transferred, 0);
  BOOST_REQUIRE(stream.last_error() == craft::make_system_error_code(EPIPE));
}

BOOST_FIXTURE_TEST_CASE(unix_socket_stream_shutdown, UnixSocketStreamFixture)
{
  connect_endpoints();

  // Shutdown write side
  auto status = local_endpoint.stream->shutdown();
  BOOST_REQUIRE_EQUAL(status, craft::TcpStream::Status::success);

  // Test shutdown by trying to read synchronously - should get EOF
  craft::Buffer recv_buf;
  recv_buf.resize(16);
  craft::MutableBuffer mb { recv_buf, 0 };
  auto result = remote_endpoint.stream->read(mb);
  BOOST_REQUIRE_EQUAL(result.status, craft::TcpStream::Status::eof);
  BOOST_REQUIRE_EQUAL(result.bytes_transferred, 0);
}

BOOST_FIXTURE_TEST_CASE(unix_socket_stream_handshake, UnixSocketStreamFixture)
{
  connect_endpoints();

  // Test handshake methods (should succeed for Unix sockets)
  auto client_status = local_endpoint.stream->client_handshake();
  BOOST_REQUIRE_EQUAL(client_status, craft::TcpStream::Status::success);

  auto server_status = remote_endpoint.stream->server_handshake();
  BOOST_REQUIRE_EQUAL(server_status, craft::TcpStream::Status::success);
}

BOOST_FIXTURE_TEST_CASE(unix_socket_stream_protocol_info, UnixSocketStreamFixture)
{
  connect_endpoints();

  // Verify protocol information
  BOOST_REQUIRE_EQUAL(local_endpoint.stream->protocol(), AF_UNIX);
  BOOST_REQUIRE_EQUAL(remote_endpoint.stream->protocol(), AF_UNIX);

  // Verify native handles are valid
  BOOST_REQUIRE_GE(local_endpoint.stream->native().get(), 0);
  BOOST_REQUIRE_GE(remote_endpoint.stream->native().get(), 0);
  BOOST_REQUIRE_NE(local_endpoint.stream->native().get(), remote_endpoint.stream->native().get());
}
