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

#ifndef CRAFT_ADDRESS_HPP
#define CRAFT_ADDRESS_HPP

#include <boost/asio/ip/address.hpp>
#include "craft/filesystem.hpp"
#include <iosfwd>
#include <optional>
#include <variant>

namespace craft {
namespace detail {
/*
 * Kept out of Address (rather than a private nested struct) because GCC
 * 7.5.0's <variant> hits a bug computing is_default_constructible for a
 * class nested in the same class that declares the std::variant member --
 * it tries to evaluate NetworkAddress's member initializers as if
 * Address were still incomplete, even though NetworkAddress itself has
 * already been fully parsed.
 */
struct NetworkAddress {
  boost::asio::ip::address ip{};
  unsigned short port{};
};
}  // namespace detail

/**
 * Helper class to handle IP address and port pairs or Unix socket paths.
 */
class Address {
public:
  enum class Type {
    network,  // IP address with port
    unix_socket  // Filesystem path
  };

  /**
   * Default constructor.
   */
  Address()
    : data_(detail::NetworkAddress{})
  {
  }

  /**
   * Construct Address from given IP string and port.
   */
  Address(const std::string& ip, unsigned short port);

  Address(const boost::asio::ip::address& addr, unsigned short port)
    : data_(detail::NetworkAddress{addr, port})
  {
  }

  /**
   * Construct Address from Unix socket path.
   */
  explicit Address(const craft::fs::path& path)
    : data_(path)
  {
  }
  /**
   * Return address type.
   */
  Type type() const {
    return std::holds_alternative<craft::fs::path>(data_) ?
           Type::unix_socket : Type::network;
  }

  /**
   * Return IP part of the address (network addresses only).
   */
  const boost::asio::ip::address& ip() const {
    return std::get<detail::NetworkAddress>(data_).ip;
  }

  /**
   * Return port part of the address (network addresses only).
   */
  const unsigned short& port() const {
    return std::get<detail::NetworkAddress>(data_).port;
  }

  /**
   * Return Unix socket path (Unix socket addresses only).
   */
  const craft::fs::path& path() const {
    return std::get<craft::fs::path>(data_);
  }

  /**
   * Return true if address is unspecified.
   */
  bool empty() const {
    if (type() == Type::network) {
      return std::get<detail::NetworkAddress>(data_).ip.is_unspecified();
    } else {
      return std::get<craft::fs::path>(data_).empty();
    }
  }
  std::string to_string() const;

  bool operator<(const Address& other) const
  {
    if (type() != other.type()) {
      return type() < other.type();
    }
    if (type() == Type::network) {
      const auto& net1 = std::get<detail::NetworkAddress>(data_);
      const auto& net2 = std::get<detail::NetworkAddress>(other.data_);
      return std::tie(net1.ip, net1.port) < std::tie(net2.ip, net2.port);
    } else {
      return std::get<craft::fs::path>(data_) <
             std::get<craft::fs::path>(other.data_);
    }
  }

private:
  std::variant<detail::NetworkAddress, craft::fs::path> data_;
};

/**
 * Helper to split address and port from <ip>:<port> representation.
 *
 * @return String address part and port.
 * @throw InvalidArgumentError if address is empty or port is invalid.
 */
std::pair<std::string, unsigned short> split_address_and_port(
  const std::string& str);

/**
 * Parse address from string representation.
 *
 * Parsing logic:
 * - If the string contains ':' and matches network address format
 *   (<ip>:<port> for IPv4 or [<ip>]:<port> for IPv6), returns a network address.
 * - If the string is a valid IPv4 or IPv6 address WITHOUT a port, throws
 *   InvalidArgumentError requiring a port to be specified.
 * - Otherwise, treats the string as a Unix socket path.
 *
 * Examples:
 * - "192.168.1.1:8080" -> network address (IPv4)
 * - "[2001:db8::1]:8080" -> network address (IPv6)
 * - "192.168.1.1" -> throws InvalidArgumentError (IP without port)
 * - "/tmp/socket" -> Unix socket path
 * - "test.sock" -> Unix socket path
 *
 * @param str String to parse
 * @return Address object (network or Unix socket)
 * @throw InvalidArgumentError if string is an IP address without port,
 *        or has invalid format
 */
Address make_address(const std::string& str);

/**
 * Parse address from string with default port.
 *
 * This function attempts to parse the string as a network address, using
 * the provided default_port if no port is specified in the string.
 *
 * Parsing logic:
 * - If the string contains a port (e.g., "192.168.1.1:8080"), uses that port
 *   and ignores default_port.
 * - If the string is a valid IPv4 or IPv6 address without a port, uses
 *   default_port.
 * - If the string is not a valid IP address, returns std::nullopt.
 *
 * Examples:
 * - ("192.168.1.1", 50002) -> "192.168.1.1:50002"
 * - ("192.168.1.1:8080", 50002) -> "192.168.1.1:8080" (explicit port used)
 * - ("[2001:db8::1]", 50002) -> "[2001:db8::1]:50002"
 * - ("/tmp/socket", 50002) -> std::nullopt (not an IP address)
 *
 * @param str String to parse (IP address with or without port)
 * @param default_port Port to use if not specified in str
 * @return Optional Address with network type, or std::nullopt if str is not
 *         a valid IP address
 */
std::optional<Address> make_address(
  const std::string& str, unsigned short default_port);

/**
 * Helper to make address from struct sockaddr.
 * @param addr_storage Pointer to sockaddr_storage
 * @param addr_len Lenght of sockaddr_storage
 *
 * @return Address
 * @throw InvalidArgumentError if address cannot be deduced
 */

Address make_address(
  const struct sockaddr_storage& addr_storage, socklen_t addr_len);

/**
 * Parse address from string with default port.
 *
 * This function attempts to parse the string containing hostname or IP address
 * as a network address, using the provided default_port if no port is specified
 * in the string.
 *
 * Parsing logic:
 * - If the string contains a port (e.g., "192.168.1.1:8080") and valid IPv4 or
 *   IPv6 address, uses that port and ignores default_port.
 * - If the string contains a port (e.g., "192.168.1.1:8080"), uses that port
 *   and ignores default_port. It checks if string is not a valid IPv4 or IPv6
 *   address it considers string contains hostname and tries to resolve hostname
 *   to binded IP addresses.
 * - If the string is a valid IPv4 or IPv6 address without a port, uses
 *   default_port.
 * - If string is not a valid IPv4 or IPv6 address without a port, uses
 *   default_port. It tries to resolve hostname to binded IP addresses.
 * - If the string is not a valid IP address, returns std::nullopt.
 *
 * Examples:
 * - ("192.168.1.1", 50002) -> "192.168.1.1:50002"
 * - ("192.168.1.1:8080", 50002) -> "192.168.1.1:8080" (explicit port used)
 * - ("[2001:db8::1]", 50002) -> "[2001:db8::1]:50002"
 * - ("localhost", 50002) -> "127.0.0.1:50002"
 * - ("localhost:8080", 50002) -> "127.0.0.1:8080" (explicit port used)
 * - ("/tmp/socket", 50002) -> std::nullopt (not an IP address)
 *
 * @param str String to parse (IP address with or without port)
 * @param default_port Port to use if not specified in str
 * @return Optional Address with network type, or std::nullopt if str is not
 *         a valid IP address
 */
std::optional<craft::Address> resolve_address(
  const std::string& str, unsigned short default_port);

/**
 * Write address in ostream. The format is <ip>:<port>.
 */
std::ostream& operator<<(std::ostream& os, const Address& address);

/**
 * Write Address::Type in ostream.
 */
std::ostream& operator<<(std::ostream& os, const Address::Type& type);

bool operator==(const Address&, const Address&);
static inline bool operator!=(const Address& left, const Address& right)
{
  return !(left == right);
}
} // namespace craft

#endif /* CRAFT_ADDRESS_HPP */
