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
#include "craft/filesystem.hpp"

#include <boost/asio/ip/tcp.hpp>

#include <algorithm>
#include <limits>
#include <ostream>
#include <sstream>
#include <sys/un.h>
#include <vector>

static std::string unescape_ip(const std::string& ip)
{
  auto ret = ip;
  ret.erase(std::remove_if(ret.begin(), ret.end(),
              [](auto c) { return c == '[' || c == ']'; }),
    ret.end());
  return ret;
}

craft::Address::Address(const std::string& ip, unsigned short port)
try : data_(detail::NetworkAddress {
  boost::asio::ip::make_address(unescape_ip(ip)), port }) {
} catch (const boost::exception& e) {
  CRAFT_THROW_ERROR(
    InvalidArgument, "Failed to construct address: " << ip << ":" << port);
}

std::pair<std::string, unsigned short> craft::split_address_and_port(
  const std::string& str)
{
  const auto sep = str.rfind(':');
  if (sep == std::string::npos) {
    CRAFT_THROW_ERROR(craft::InvalidArgument, "Port is empty");
  } else if (sep == 0) {
    CRAFT_THROW_ERROR(craft::InvalidArgument, "Address is empty");
  } else {
    const auto address = str.substr(0, sep);

    // Validate address format
    // For IPv6 addresses in brackets [addr]:port, the address part contains colons
    // For IPv4 addresses, no colons in address part
    if (!address.empty() && address.front() == '[') {
      // IPv6 address - must end with ]
      if (address.back() != ']') {
        CRAFT_THROW_ERROR(craft::InvalidArgument, "IPv6 address missing closing bracket");
      }
    } else {
      // IPv4 or invalid - should have no colons in address part
      const auto delims = std::count(address.begin(), address.end(), ':');
      if (delims != 0) {
        CRAFT_THROW_ERROR(craft::InvalidArgument, "Wrong address/port format");
      }
    }

    int port_num;
    try {
      const auto port = str.substr(sep + 1);
      size_t pos = 0;
      port_num = std::stoi(port, &pos);
      if (pos != port.size()) {
        throw std::invalid_argument { "extra characters" };
      }
    } catch (const std::logic_error& e) {
      CRAFT_THROW_ERROR(
        craft::InvalidArgument, "Failed to parse port: " << e.what());
    }
    if (port_num < 0 || port_num > std::numeric_limits<unsigned short>::max()) {
      CRAFT_THROW_ERROR(craft::InvalidArgument, "Port value out of range");
    }
    return std::make_pair(address, static_cast<unsigned short>(port_num));
  }
}

// Helper function to check if a string is a valid IP address
static bool is_ip_address(const std::string& str)
{
  boost::system::error_code ec;
  boost::asio::ip::make_address(unescape_ip(str), ec);
  return !ec;
}

#include <iostream>
craft::Address craft::make_address(const std::string& str)
try {
  // First, check if the string contains a port separator
  if (str.find(':') != std::string::npos) {
    // Looks like it might be a network address with port, try to parse it
    const auto addr_port = split_address_and_port(str);
    return { addr_port.first, addr_port.second };
  }

  // No colon found - check if it's a valid IP address without port
  if (is_ip_address(str)) {
    CRAFT_THROW_ERROR(InvalidArgument,
      "Network address without port: " << str << ". Port is required.");
  }

  // Otherwise, treat as Unix socket path
  return Address(craft::fs::path(str));
} catch (const std::exception& e) {
  CRAFT_THROW_ERROR(
    InvalidArgument, "Failed to make address: " << str << ": " << e.what());
}

std::optional<craft::Address> craft::make_address(
  const std::string& str, unsigned short default_port)
{
  try {
    // First, try to parse the string as-is (might contain port)
    if (str.find(':') != std::string::npos) {
      try {
        const auto addr_port = split_address_and_port(str);
        return Address(addr_port.first, addr_port.second);
      } catch (const InvalidArgument&) {
        // If split fails, fall through to treat as IP without port
      }
    }

    // Check if it's a valid IP address without port
    if (is_ip_address(str)) {
      // Use the default port
      return Address(str, default_port);
    }

    // Not a valid IP address
    return std::nullopt;
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

craft::Address craft::make_address(
  const struct sockaddr_storage& addr_storage, socklen_t addr_len)
{
  // Handle IPv4, IPv6, and Unix sockets
  if (addr_storage.ss_family == AF_INET) {
    if (addr_len < sizeof(struct sockaddr_in)) {
      CRAFT_THROW_ERROR(InvalidArgument,
        "Address storage size too small for sockaddr_in: " << addr_len);
    }
    const sockaddr_in* addr
      = reinterpret_cast<const sockaddr_in*>(&addr_storage);
    char ip[INET_ADDRSTRLEN];
    if (::inet_ntop(AF_INET, &addr->sin_addr, ip, sizeof(ip)) == nullptr) {
      CRAFT_THROW_ERROR(
        InvalidArgument, "Failed to convert IPv4 address to string");
    }
    return { std::string(ip), ntohs(addr->sin_port) };
  } else if (addr_storage.ss_family == AF_INET6) {
    if (addr_len < sizeof(struct sockaddr_in6)) {
      CRAFT_THROW_ERROR(InvalidArgument,
        "Address storage size too small for sockaddr_in: " << addr_len);
    }
    const sockaddr_in6* addr
      = reinterpret_cast<const sockaddr_in6*>(&addr_storage);
    char ip[INET6_ADDRSTRLEN];
    if (::inet_ntop(AF_INET6, &addr->sin6_addr, ip, sizeof(ip)) == nullptr) {
      CRAFT_THROW_ERROR(
        InvalidArgument, "Failed to convert IPv6 address to string");
    }
    return { std::string(ip), ntohs(addr->sin6_port) };
  } else if (addr_storage.ss_family == AF_UNIX) {
    // For Unix sockets, getsockname() returns the actual length of the path
    // plus the offset to sun_path, not the full sockaddr_un size
    if (addr_len < offsetof(struct sockaddr_un, sun_path)) {
      CRAFT_THROW_ERROR(InvalidArgument,
        "Address storage size too small for sockaddr_un: " << addr_len);
    }
    const sockaddr_un* addr
      = reinterpret_cast<const sockaddr_un*>(&addr_storage);
    return Address(craft::fs::path(addr->sun_path));
  }
  CRAFT_THROW_ERROR(
    InvalidArgument, "Unknown address family " << addr_storage.ss_family);
}

static craft::Address hostname_to_ip(
  const std::string& host, const unsigned short port)
{
  try {
    boost::asio::io_context io_context;
    boost::asio::ip::tcp::resolver resolver(io_context);

    try {
      std::string port_str = std::to_string(port);
      auto endpoints = resolver.resolve(host, port_str.data());
      for (const auto& endpoint : endpoints) {
        return craft::Address { endpoint.endpoint().address(),
          endpoint.endpoint().port() };
      }
    } catch (const boost::exception& e) {
      CRAFT_THROW_ERROR(
          craft::InvalidArgument, "Address resolution failed: " << host << ":"
                                                                << port);
    }
  } catch (const boost::exception& e) {
    // If resolve hostname to IP fail
  }
  CRAFT_THROW_ERROR(
    craft::InvalidArgument, "Failed to construct address: " << host << ":"
                                                            << port);
}

std::optional<craft::Address> craft::resolve_address(
  const std::string& str, unsigned short default_port)
{
  // First, try to parse as IP address
  auto addr_opt = make_address(str, default_port);
  if (addr_opt.has_value()) {
    return addr_opt;
  }

  // Fall back to hostname resolution
  try {
    if (str.find(':') != std::string::npos) {
      const auto addr_port = split_address_and_port(str);
      return hostname_to_ip(addr_port.first, addr_port.second);
    }
    return hostname_to_ip(str, default_port);
  } catch (const std::exception&) {
    // If resolve hostname to IP fail
  }
  return std::nullopt;
}

std::ostream& craft::operator<<(std::ostream& os, const Address& address)
{
  if (address.type() == Address::Type::unix_socket) {
    return os << address.path().string();
  } else {
    if (address.ip().is_v6()) {
      return (os << "[" << address.ip().to_string()
                 << "]:" << std::to_string(address.port()));
    } else {
      return (os << address.ip().to_string() << ":"
                 << std::to_string(address.port()));
    }
  }
}

std::ostream& craft::operator<<(std::ostream& os, const Address::Type& type)
{
  switch (type) {
    case Address::Type::network:
      return os << "network";
    case Address::Type::unix_socket:
      return os << "unix_socket";
    default:
      return os << "unknown";
  }
}

bool craft::operator==(const Address& left, const Address& right)
{
  if (left.type() != right.type()) {
    return false;
  }
  if (left.type() == Address::Type::network) {
    return left.ip() == right.ip() && left.port() == right.port();
  } else {
    return left.path() == right.path();
  }
}

std::string craft::Address::to_string() const
{
  std::ostringstream oss;
  oss << *this;
  return oss.str();
}
