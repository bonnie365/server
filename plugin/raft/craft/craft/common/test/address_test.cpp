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

#include "craft/address.hpp"
#include "craft/exception.hpp"

#include <boost/test/unit_test.hpp>
#include "craft/filesystem.hpp"
#include <sys/socket.h>
#include <sys/un.h>

BOOST_AUTO_TEST_CASE(address_make_ipv4)
{
  auto addr = craft::make_address("127.0.0.1:123");
  BOOST_REQUIRE(addr.to_string() == "127.0.0.1:123");
}

BOOST_AUTO_TEST_CASE(address_make_empty_ip_ipv4)
{
  BOOST_REQUIRE_THROW(craft::make_address(":123"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(address_make_empty_port_ipv4)
{
  BOOST_REQUIRE_THROW(
    craft::make_address("127.0.0.1:"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(address_make_ipv6)
{
  auto addr = craft::make_address("[::1]:123");
  BOOST_REQUIRE(addr.to_string() == "[::1]:123");
}

BOOST_AUTO_TEST_CASE(address_construct_ipv6)
{
  craft::Address addr { "[::1]", 123 };
  BOOST_REQUIRE(addr.to_string() == "[::1]:123");
}

BOOST_AUTO_TEST_CASE(address_make_empty_ip_ipv6)
{
  BOOST_REQUIRE_THROW(craft::make_address("[]:"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(address_make_empty_port_ipv6)
{
  BOOST_REQUIRE_THROW(craft::make_address("[::1]:"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(address_make_port_too_large)
{
  BOOST_REQUIRE_THROW(
    craft::make_address("127.0.0.1:123123"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(address_make_port_negative)
{
  BOOST_REQUIRE_THROW(
    craft::make_address("127.0.0.1:-123"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_ipv4)
{
  const auto [addr, port] = craft::split_address_and_port("127.0.0.1:123");
  BOOST_REQUIRE_EQUAL(addr, "127.0.0.1");
  BOOST_REQUIRE_EQUAL(port, 123);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_empty_ip_ipv4)
{
  BOOST_REQUIRE_THROW(
    craft::split_address_and_port(":123"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_no_port_ipv4)
{
  BOOST_REQUIRE_THROW(
    craft::split_address_and_port("127.0.0.1"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_empty_port_ipv4)
{
  BOOST_REQUIRE_THROW(
    craft::split_address_and_port("127.0.0.1:"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_ipv6)
{
  const auto [addr, port] = craft::split_address_and_port("[::1]:123");
  BOOST_REQUIRE_EQUAL(addr, "[::1]");
  BOOST_REQUIRE_EQUAL(port, 123);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_empty_ip_ipv6)
{
  BOOST_REQUIRE_THROW(
    craft::split_address_and_port("[]:"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_empty_no_port_ipv6)
{
  BOOST_REQUIRE_THROW(
    craft::split_address_and_port("[]"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_no_port_ipv6)
{
  BOOST_REQUIRE_THROW(
    craft::split_address_and_port("::1"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_no_port_ipv6_brackets)
{
  BOOST_REQUIRE_THROW(
    craft::split_address_and_port("[::1]"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_empty_port_ipv6)
{
  BOOST_REQUIRE_THROW(
    craft::split_address_and_port("[::1]:"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_port_too_large)
{
  BOOST_REQUIRE_THROW(
    craft::split_address_and_port("[::1]:123123"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(split_address_and_port_port_negarive)
{
  BOOST_REQUIRE_THROW(
    craft::split_address_and_port("[::1]:-123"), craft::InvalidArgument);
}

// Unix Domain Socket Address Tests

BOOST_AUTO_TEST_CASE(address_unix_socket_construct)
{
  craft::fs::path socket_path("/tmp/test_socket");
  craft::Address addr(socket_path);

  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE_EQUAL(addr.path(), socket_path);
  BOOST_REQUIRE_EQUAL(addr.to_string(), socket_path.string());
}

BOOST_AUTO_TEST_CASE(address_unix_socket_empty_path)
{
  craft::fs::path empty_path;
  craft::Address addr(empty_path);

  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE(addr.empty());
}

BOOST_AUTO_TEST_CASE(address_unix_socket_relative_path)
{
  craft::fs::path relative_path("./test_socket");
  craft::Address addr(relative_path);

  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE_EQUAL(addr.path(), relative_path);
  BOOST_REQUIRE(!addr.empty());
}

BOOST_AUTO_TEST_CASE(address_unix_socket_absolute_path)
{
  craft::fs::path absolute_path("/var/run/test_socket");
  craft::Address addr(absolute_path);

  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE_EQUAL(addr.path(), absolute_path);
  BOOST_REQUIRE(!addr.empty());
}

BOOST_AUTO_TEST_CASE(address_unix_socket_comparison)
{
  craft::fs::path path1("/tmp/socket1");
  craft::fs::path path2("/tmp/socket2");
  craft::fs::path path1_copy("/tmp/socket1");

  craft::Address addr1(path1);
  craft::Address addr2(path2);
  craft::Address addr1_copy(path1_copy);

  BOOST_REQUIRE(addr1 == addr1_copy);
  BOOST_REQUIRE(addr1 != addr2);
  BOOST_REQUIRE(addr1 < addr2); // lexicographic ordering
}

BOOST_AUTO_TEST_CASE(address_unix_socket_vs_network_comparison)
{
  craft::fs::path socket_path("/tmp/test_socket");
  craft::Address unix_addr(socket_path);
  craft::Address network_addr("127.0.0.1", 8080);

  BOOST_REQUIRE(unix_addr != network_addr);
  // Unix socket addresses should sort before network addresses
  BOOST_REQUIRE(network_addr < unix_addr);
}

BOOST_AUTO_TEST_CASE(address_make_from_sockaddr_unix)
{
  sockaddr_un unix_addr{};
  unix_addr.sun_family = AF_UNIX;
  std::string test_path = "/tmp/test_socket";
  std::strncpy(unix_addr.sun_path, test_path.c_str(), sizeof(unix_addr.sun_path) - 1);
  unix_addr.sun_path[sizeof(unix_addr.sun_path) - 1] = '\0';

  sockaddr_storage storage{};
  std::memcpy(&storage, &unix_addr, sizeof(unix_addr));

  auto addr = craft::make_address(storage, sizeof(unix_addr));

  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE_EQUAL(addr.path().string(), test_path);
}

BOOST_AUTO_TEST_CASE(address_make_from_sockaddr_unix_short_path)
{
  sockaddr_un unix_addr{};
  unix_addr.sun_family = AF_UNIX;
  std::string test_path = "socket";
  std::strncpy(unix_addr.sun_path, test_path.c_str(), sizeof(unix_addr.sun_path) - 1);
  unix_addr.sun_path[sizeof(unix_addr.sun_path) - 1] = '\0';

  sockaddr_storage storage{};
  std::memcpy(&storage, &unix_addr, sizeof(unix_addr));

  auto addr = craft::make_address(storage, sizeof(unix_addr));

  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE_EQUAL(addr.path().string(), test_path);
}

BOOST_AUTO_TEST_CASE(address_unix_socket_stream_output)
{
  craft::fs::path socket_path("/tmp/test_socket");
  craft::Address addr(socket_path);

  std::ostringstream oss;
  oss << addr;

  BOOST_REQUIRE_EQUAL(oss.str(), socket_path.string());
}

BOOST_AUTO_TEST_CASE(address_network_type_check)
{
  craft::Address network_addr("127.0.0.1", 8080);

  BOOST_REQUIRE_EQUAL(network_addr.type(), craft::Address::Type::network);
  BOOST_REQUIRE(!network_addr.empty());
  BOOST_REQUIRE_EQUAL(network_addr.ip().to_string(), "127.0.0.1");
  BOOST_REQUIRE_EQUAL(network_addr.port(), 8080);
}

BOOST_AUTO_TEST_CASE(address_default_constructor_type)
{
  craft::Address addr;

  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::network);
  BOOST_REQUIRE(addr.empty());
}

// New behavior tests: IP addresses without ports

BOOST_AUTO_TEST_CASE(address_ipv4_without_port_throws)
{
  // IPv4 address without port should throw error
  BOOST_REQUIRE_THROW(
    craft::make_address("192.168.1.1"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(address_ipv6_without_port_throws)
{
  // IPv6 address without port should throw error
  BOOST_REQUIRE_THROW(
    craft::make_address("2001:db8::1"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(address_ipv6_brackets_without_port_throws)
{
  // IPv6 address in brackets without port should throw error
  BOOST_REQUIRE_THROW(
    craft::make_address("[2001:db8::1]"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(address_localhost_ipv4_without_port_throws)
{
  // Localhost IPv4 without port should throw error
  BOOST_REQUIRE_THROW(
    craft::make_address("127.0.0.1"), craft::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(address_localhost_ipv6_without_port_throws)
{
  // Localhost IPv6 without port should throw error
  BOOST_REQUIRE_THROW(
    craft::make_address("::1"), craft::InvalidArgument);
}

// Tests for make_address with default port

BOOST_AUTO_TEST_CASE(address_ipv4_with_default_port)
{
  // IPv4 address without port uses default port
  auto addr_opt = craft::make_address("192.168.1.1", 50002);
  BOOST_REQUIRE(addr_opt.has_value());
  BOOST_REQUIRE_EQUAL(addr_opt->to_string(), "192.168.1.1:50002");
  BOOST_REQUIRE_EQUAL(addr_opt->type(), craft::Address::Type::network);
}

BOOST_AUTO_TEST_CASE(address_ipv4_with_explicit_port_ignores_default)
{
  // IPv4 address with explicit port ignores default port
  auto addr_opt = craft::make_address("192.168.1.1:4567", 50002);
  BOOST_REQUIRE(addr_opt.has_value());
  BOOST_REQUIRE_EQUAL(addr_opt->to_string(), "192.168.1.1:4567");
  BOOST_REQUIRE_EQUAL(addr_opt->port(), 4567);
}

BOOST_AUTO_TEST_CASE(address_ipv6_with_default_port)
{
  // IPv6 address without port uses default port
  auto addr_opt = craft::make_address("2001:db8::1", 50002);
  BOOST_REQUIRE(addr_opt.has_value());
  BOOST_REQUIRE_EQUAL(addr_opt->to_string(), "[2001:db8::1]:50002");
  BOOST_REQUIRE_EQUAL(addr_opt->type(), craft::Address::Type::network);
}

BOOST_AUTO_TEST_CASE(address_ipv6_with_explicit_port_ignores_default)
{
  // IPv6 address with explicit port ignores default port
  auto addr_opt = craft::make_address("[2001:db8::1]:4567", 50002);
  BOOST_REQUIRE(addr_opt.has_value());
  BOOST_REQUIRE_EQUAL(addr_opt->to_string(), "[2001:db8::1]:4567");
  BOOST_REQUIRE_EQUAL(addr_opt->port(), 4567);
}

BOOST_AUTO_TEST_CASE(address_localhost_ipv4_with_default_port)
{
  // Localhost IPv4 without port uses default port
  auto addr_opt = craft::make_address("127.0.0.1", 8080);
  BOOST_REQUIRE(addr_opt.has_value());
  BOOST_REQUIRE_EQUAL(addr_opt->to_string(), "127.0.0.1:8080");
}

BOOST_AUTO_TEST_CASE(address_localhost_ipv6_with_default_port)
{
  // Localhost IPv6 without port uses default port
  auto addr_opt = craft::make_address("::1", 8080);
  BOOST_REQUIRE(addr_opt.has_value());
  BOOST_REQUIRE_EQUAL(addr_opt->to_string(), "[::1]:8080");
}

BOOST_AUTO_TEST_CASE(address_non_ip_with_default_port_returns_nullopt)
{
  // Non-IP string with default port returns nullopt (not a valid IP)
  auto addr_opt = craft::make_address("/tmp/socket", 50002);
  BOOST_REQUIRE(!addr_opt.has_value());
}

BOOST_AUTO_TEST_CASE(address_invalid_ip_with_default_port_returns_nullopt)
{
  // Invalid IP string with default port returns nullopt
  auto addr_opt = craft::make_address("not.an.ip.address", 50002);
  BOOST_REQUIRE(!addr_opt.has_value());
}

// Tests for Unix socket path detection

BOOST_AUTO_TEST_CASE(address_unix_socket_path_absolute)
{
  // Absolute path is treated as Unix socket
  auto addr = craft::make_address("/tmp/test.sock");
  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE_EQUAL(addr.path().string(), "/tmp/test.sock");
}

BOOST_AUTO_TEST_CASE(address_unix_socket_path_relative)
{
  // Relative path is treated as Unix socket
  auto addr = craft::make_address("./test.sock");
  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE_EQUAL(addr.path().string(), "./test.sock");
}

BOOST_AUTO_TEST_CASE(address_unix_socket_path_simple)
{
  // Simple filename (not an IP) is treated as Unix socket
  auto addr = craft::make_address("test.sock");
  BOOST_REQUIRE_EQUAL(addr.type(), craft::Address::Type::unix_socket);
  BOOST_REQUIRE_EQUAL(addr.path().string(), "test.sock");
}

// Tests for resolve_address with default port

BOOST_AUTO_TEST_CASE(resolve_address_hostname_with_default_port)
{
  // Hostname address without port uses default port
  auto addr_opt = craft::resolve_address("localhost", 50002);
  BOOST_REQUIRE(addr_opt.has_value());
  BOOST_REQUIRE(addr_opt->ip().is_loopback());
  BOOST_REQUIRE_EQUAL(addr_opt->port(), 50002);
  BOOST_REQUIRE_EQUAL(addr_opt->type(), craft::Address::Type::network);
}

BOOST_AUTO_TEST_CASE(resolve_address_hostname_with_explicit_port_ignores_default)
{
  // Hostname with explicit port ignores default port
  // Empty address should resolve to localhost with default port
  auto addr_opt = craft::resolve_address("localhost:4567", 50002);
  BOOST_REQUIRE(addr_opt.has_value());
  BOOST_REQUIRE(addr_opt->ip().is_loopback());
  BOOST_REQUIRE_EQUAL(addr_opt->port(), 4567);
  BOOST_REQUIRE_EQUAL(addr_opt->type(), craft::Address::Type::network);
}

BOOST_AUTO_TEST_CASE(resolve_address_with_empty_address_default_port)
{
  // Hostname with explicit port ignores default port
  auto addr_opt = craft::resolve_address("", 50002);
  BOOST_REQUIRE(addr_opt.has_value());
  BOOST_REQUIRE(addr_opt->ip().is_loopback());
  BOOST_REQUIRE_EQUAL(addr_opt->port(), 50002);
  BOOST_REQUIRE_EQUAL(addr_opt->type(), craft::Address::Type::network);
}

BOOST_AUTO_TEST_CASE(resolve_address_non_ip_with_default_port_returns_nullopt)
{
  // Unix socket (Non-IP and not a hostname) with default port returns nullopt
  // (not a valid IP)
  auto addr_opt = craft::resolve_address("/tmp/socket", 50002);
  BOOST_REQUIRE(!addr_opt.has_value());
}
