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

/**
 * Basic identifier type.
 *
 * The id currently allows storing either UUID or max
 * 15 byte string.
 *
 * The serialized format of the id has a format header
 * which can be used to extend the allowed formats of the
 * id in the future.
 *
 * Formats:
 *   0 - UUID or a string at most 15 bytes long.
 */

#ifndef CRAFT_ID_HPP
#define CRAFT_ID_HPP

#include "byte.hpp"
#include "exception.hpp"

// #include <arpa/inet.h> // Network byte order conversion
#include <cassert>
#include <cstring> // memcmp()
#include <cstdint>

#include <functional> // for hash specialization
#include <iosfwd>
#include <limits>
#include <sstream>
#include <string>

namespace craft {

class Id {
public:
  /* Maximum size in bytes of an Id value. The on-wire and in-memory
   * representations are both fixed at this width, and parsers of
   * untrusted input (e.g. craft::read_id() for capnp Data fields)
   * must reject anything larger. Kept in sync with the storage union
   * by a static_assert in the private section. */
  static constexpr size_t max_size = 16;

  // Default constructor
  Id()
    : uuid_()
  {
    memset(&uuid_, 0, sizeof(uuid_));
  }

  /* Explicit definition of default ctor invalidates all implicit ctors
   * so copy- and move- ctors must be defined explicitly as well.
   * The former is required for e.g. std::unordered_map<craft::Id, ...> */
  Id(const Id& in) : uuid_() { memcpy(&uuid_, &in.uuid_, sizeof(uuid_)); }
  Id(Id&& in)      : uuid_() { memcpy(&uuid_, &in.uuid_, sizeof(uuid_)); }

  /**
   * Construct id from string
   *
   * If the string length is < 16, the string is copied verbatim,
   * if the string size is equal to uuid string length, it is interpret as
   * UUID.
   */
  Id(const std::string&);

  Id(const void* ptr, size_t size)
  {
    /* Throw rather than assert: in release builds the assert is
     * compiled out and untrusted-input call sites (capnp wire data
     * for any Id field) would silently write past uuid_. */
    if (size > max_size) {
      std::ostringstream oss;
      oss << "Id size " << size << " exceeds maximum " << max_size;
      throw InvalidArgument(oss.str());
    }
    memset(&uuid_, 0, sizeof(uuid_));
    memcpy(&uuid_, ptr, size);
  }

  const Byte* data() const { return uuid_.b; }

  size_t data_size() const
  {
    size_t last_nonzero = std::numeric_limits<size_t>::max();
    for (size_t i = 0; i < sizeof(uuid_.b); ++i) {
      if (uuid_.b[i])
        last_nonzero = i;
    }
    return (last_nonzero + 1);
  }

  bool operator<(const Id& other) const
  {
    return (memcmp(&uuid_, &other.uuid_, sizeof(uuid_)) < 0);
  }

  bool operator==(const Id& other) const
  {
    return (memcmp(&uuid_, &other.uuid_, sizeof(uuid_)) == 0);
  }

  bool operator!=(const Id& other) const
  {
    return (memcmp(&uuid_, &other.uuid_, sizeof(uuid_)) != 0);
  }

  const Id& operator=(const Id& other)
  {
    memcpy(&uuid_, &other.uuid_, sizeof(uuid_));
    return *this;
  }

  std::string to_string() const;

  std::ostream& write(std::ostream& os) const;

  // Generate random id
  static Id random();

  // Return nil id
  static const Id& nil() { return nil_; }

  bool is_nil() const { return *this == nil_; }

  std::size_t hash() const noexcept
  {
    std::size_t h = std::hash<uint64_t>{}(uuid_.i[0]);
    h ^= std::hash<uint64_t>{}(uuid_.i[1]) << 1;
    return h;
  }

private:
  static const Id nil_;
  union {
    Byte b[16];
    uint64_t i[2];
  } uuid_;
  static_assert(sizeof(uuid_) == max_size,
    "Id::uuid_ storage size must match Id::max_size");
};

struct IdEqual {
  bool operator()(const Id& lhs, const Id& rhs) const { return (lhs == rhs); }
};

std::ostream& operator<<(std::ostream&, const Id&);
std::istream& operator>>(std::istream&, Id&);
} // namespace craft

namespace std {
// Hash object specialization for containers
template <>
struct hash<craft::Id> {
  std::size_t operator()(const craft::Id& id) const noexcept {
    return id.hash();
  }
};
} // namespace std

#endif // CRAFT_ID_HPP
