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

#ifndef CRAFT_VARIANT_SOCKET_HPP
#define CRAFT_VARIANT_SOCKET_HPP

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <functional>
#include <variant>

namespace craft {

/**
 * Variant socket that can hold either a TCP IP socket or a Unix domain socket
 */
class VariantSocket {
public:
  using tcp_socket_type = boost::asio::ip::tcp::socket;
  using unix_socket_type = boost::asio::local::stream_protocol::socket;
  using variant_type = std::variant<tcp_socket_type, unix_socket_type>;

  // Constructors
  explicit VariantSocket(boost::asio::io_context& io_context)
    : socket_(tcp_socket_type(io_context))
  {
  }

  VariantSocket(
    boost::asio::io_context& io_context, boost::asio::ip::tcp /*protocol*/)
    : socket_(tcp_socket_type(io_context))
  {
  }

  VariantSocket(boost::asio::io_context& io_context,
    boost::asio::local::stream_protocol /*protocol*/)
    : socket_(unix_socket_type(io_context))
  {
  }

  // Move constructor and assignment
  VariantSocket(VariantSocket&& other) noexcept = default;
  VariantSocket& operator=(VariantSocket&& other) noexcept = default;

  // Delete copy constructor and assignment
  VariantSocket(const VariantSocket&) = delete;
  VariantSocket& operator=(const VariantSocket&) = delete;

  // Protocol assignment methods
  void assign(boost::asio::ip::tcp protocol, int native_socket)
  {
    if (std::holds_alternative<tcp_socket_type>(socket_)) {
      auto& tcp_sock = std::get<tcp_socket_type>(socket_);
      tcp_sock.assign(protocol, native_socket);
    } else {
      auto& io_ctx = get_io_context();
      socket_ = tcp_socket_type(io_ctx);
      std::get<tcp_socket_type>(socket_).assign(protocol, native_socket);
    }
  }

  void assign(boost::asio::local::stream_protocol protocol, int native_socket)
  {
    if (std::holds_alternative<unix_socket_type>(socket_)) {
      auto& unix_sock = std::get<unix_socket_type>(socket_);
      unix_sock.assign(protocol, native_socket);
    } else {
      auto& io_ctx = get_io_context();
      socket_ = unix_socket_type(io_ctx);
      std::get<unix_socket_type>(socket_).assign(protocol, native_socket);
    }
  }

  // Common socket operations
  bool is_open() const
  {
    return std::visit([](const auto& sock) { return sock.is_open(); }, socket_);
  }

  void cancel()
  {
    std::visit([](auto& sock) { sock.cancel(); }, socket_);
  }

  /** Non-throwing cancel. Sets @p ec to bad_descriptor when the socket is
   * not open. */
  void cancel(boost::system::error_code& ec)
  {
    std::visit([&ec](auto& sock) { sock.cancel(ec); }, socket_);
  }

  void close()
  {
    std::visit([](auto& sock) { sock.close(); }, socket_);
  }

  int release()
  {
    return std::visit([](auto& sock) { return sock.release(); }, socket_);
  }

  /** Non-throwing release. Sets @p ec to bad_descriptor when the socket is
   * not open. */
  int release(boost::system::error_code& ec)
  {
    return std::visit([&ec](auto& sock) { return sock.release(ec); }, socket_);
  }

  boost::asio::io_context& get_io_context()
  {
    return std::visit(
      [](auto& sock) -> boost::asio::io_context& {
        return static_cast<boost::asio::io_context&>(
          sock.get_executor().context());
      },
      socket_);
  }

  // Wait operations
  enum wait_type {
    wait_read = boost::asio::socket_base::wait_read,
    wait_write = boost::asio::socket_base::wait_write,
    wait_error = boost::asio::socket_base::wait_error
  };

  template <typename WaitHandler>
  void async_wait(wait_type w, WaitHandler&& handler)
  {
    std::visit(
      [w, &handler](auto& sock) {
        sock.async_wait(
          static_cast<typename std::decay_t<decltype(sock)>::wait_type>(w),
          std::forward<WaitHandler>(handler));
      },
      socket_);
  }

  // Type checking
  bool is_tcp() const
  {
    return std::holds_alternative<tcp_socket_type>(socket_);
  }

  bool is_unix() const
  {
    return std::holds_alternative<unix_socket_type>(socket_);
  }

  // Access to underlying sockets (for specific operations)
  tcp_socket_type& as_tcp() { return std::get<tcp_socket_type>(socket_); }

  const tcp_socket_type& as_tcp() const
  {
    return std::get<tcp_socket_type>(socket_);
  }

  unix_socket_type& as_unix() { return std::get<unix_socket_type>(socket_); }

  const unix_socket_type& as_unix() const
  {
    return std::get<unix_socket_type>(socket_);
  }

  // Generic visitor access
  template <typename Visitor>
  auto visit(Visitor&& visitor) -> decltype(std::visit(
    std::forward<Visitor>(visitor), std::declval<variant_type&>()))
  {
    return std::visit(std::forward<Visitor>(visitor), socket_);
  }

  template <typename Visitor>
  auto visit(Visitor&& visitor) const -> decltype(std::visit(
    std::forward<Visitor>(visitor), std::declval<const variant_type&>()))
  {
    return std::visit(std::forward<Visitor>(visitor), socket_);
  }

private:
  variant_type socket_;
};

/**
 * Variant acceptor that can hold either a TCP IP acceptor or a Unix domain
 * acceptor
 */
class VariantAcceptor {
public:
  using tcp_acceptor_type = boost::asio::ip::tcp::acceptor;
  using unix_acceptor_type = boost::asio::local::stream_protocol::acceptor;
  using variant_type = std::variant<tcp_acceptor_type, unix_acceptor_type>;

  // Constructors
  explicit VariantAcceptor(boost::asio::io_context& io_context)
    : acceptor_(tcp_acceptor_type(io_context))
  {
  }

  VariantAcceptor(
    boost::asio::io_context& io_context, boost::asio::ip::tcp /*protocol*/)
    : acceptor_(tcp_acceptor_type(io_context))
  {
  }

  VariantAcceptor(boost::asio::io_context& io_context,
    boost::asio::local::stream_protocol /*protocol*/)
    : acceptor_(unix_acceptor_type(io_context))
  {
  }

  // Move constructor and assignment
  VariantAcceptor(VariantAcceptor&& other) noexcept = default;
  VariantAcceptor& operator=(VariantAcceptor&& other) noexcept = default;

  // Delete copy constructor and assignment
  VariantAcceptor(const VariantAcceptor&) = delete;
  VariantAcceptor& operator=(const VariantAcceptor&) = delete;

  // Protocol assignment methods
  void assign(boost::asio::ip::tcp protocol, int native_acceptor)
  {
    if (std::holds_alternative<tcp_acceptor_type>(acceptor_)) {
      auto& tcp_acc = std::get<tcp_acceptor_type>(acceptor_);

      tcp_acc.assign(protocol, native_acceptor);
    } else {
      auto& io_ctx = get_io_context();
      acceptor_ = tcp_acceptor_type(io_ctx);
      std::get<tcp_acceptor_type>(acceptor_).assign(protocol, native_acceptor);
    }
  }

  void assign(boost::asio::local::stream_protocol protocol, int native_acceptor)
  {
    if (std::holds_alternative<unix_acceptor_type>(acceptor_)) {
      auto& unix_acc = std::get<unix_acceptor_type>(acceptor_);
      unix_acc.assign(protocol, native_acceptor);
    } else {
      auto& io_ctx = get_io_context();
      acceptor_ = unix_acceptor_type(io_ctx);
      std::get<unix_acceptor_type>(acceptor_).assign(protocol, native_acceptor);
    }
  }

  // Common acceptor operations
  bool is_open() const
  {
    return std::visit([](const auto& acc) { return acc.is_open(); }, acceptor_);
  }

  void cancel()
  {
    std::visit([](auto& acc) { acc.cancel(); }, acceptor_);
  }

  void close()
  {
    std::visit([](auto& acc) { acc.close(); }, acceptor_);
  }

  int release()
  {
    return std::visit([](auto& acc) { return acc.release(); }, acceptor_);
  }

  /** Non-throwing release. Sets @p ec to bad_descriptor when the acceptor is
   * not open. */
  int release(boost::system::error_code& ec)
  {
    return std::visit([&ec](auto& acc) { return acc.release(ec); }, acceptor_);
  }

  boost::asio::io_context& get_io_context()
  {
    return std::visit(
      [](auto& acc) -> boost::asio::io_context& {
        return static_cast<boost::asio::io_context&>(
          acc.get_executor().context());
      },
      acceptor_);
  }

  // Wait operations
  enum wait_type {
    wait_read = boost::asio::socket_base::wait_read,
    wait_write = boost::asio::socket_base::wait_write,
    wait_error = boost::asio::socket_base::wait_error
  };

  template <typename WaitHandler>
  void async_wait(wait_type w, WaitHandler&& handler)
  {
    std::visit(
      [w, &handler](auto& acc) {
        acc.async_wait(
          static_cast<typename std::decay_t<decltype(acc)>::wait_type>(w),
          std::forward<WaitHandler>(handler));
      },
      acceptor_);
  }

  // Type checking
  bool is_tcp() const
  {
    return std::holds_alternative<tcp_acceptor_type>(acceptor_);
  }

  bool is_unix() const
  {
    return std::holds_alternative<unix_acceptor_type>(acceptor_);
  }

  // Access to underlying acceptors (for specific operations)
  tcp_acceptor_type& as_tcp() { return std::get<tcp_acceptor_type>(acceptor_); }

  const tcp_acceptor_type& as_tcp() const
  {
    return std::get<tcp_acceptor_type>(acceptor_);
  }

  unix_acceptor_type& as_unix()
  {
    return std::get<unix_acceptor_type>(acceptor_);
  }

  const unix_acceptor_type& as_unix() const
  {
    return std::get<unix_acceptor_type>(acceptor_);
  }

  // Generic visitor access
  template <typename Visitor>
  auto visit(Visitor&& visitor) -> decltype(std::visit(
    std::forward<Visitor>(visitor), std::declval<variant_type&>()))
  {
    return std::visit(std::forward<Visitor>(visitor), acceptor_);
  }

  template <typename Visitor>
  auto visit(Visitor&& visitor) const -> decltype(std::visit(
    std::forward<Visitor>(visitor), std::declval<const variant_type&>()))
  {
    return std::visit(std::forward<Visitor>(visitor), acceptor_);
  }

  /* Return native file descriptor handle without releasing the acceptor */
  int native_handle()
  {
    return std::visit(
      [](auto& acc) { return acc.native_handle(); }, acceptor_);
  }

private:
  variant_type acceptor_;
};

} // namespace craft

#endif // CRAFT_VARIANT_SOCKET_HPP
