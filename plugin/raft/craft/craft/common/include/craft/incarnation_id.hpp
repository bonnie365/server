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

/** @file incarnation_id.hpp
 *
 * Incarnation identifier type.
 *
 * The motivation for incarnation identifiers is to distinguish
 * process incarnations over restarts. For example, if the
 * process crashes and starts with the same identifier, some
 * RPC call message might get in return a response corresponding
 * to different RPC call from the previous incarnation if some
 * RPC response lingers in the network too long.
 *
 * Incarnation identifiers must be stored into stable storage
 * and incremented on every process restart.
 *
 * Value 0 denotes null/empty/initial value.
 */

#ifndef CRAFT_INCARNATION_ID_HPP
#define CRAFT_INCARNATION_ID_HPP

#include <cassert>
#include <ostream>

namespace craft {
class IncarnationId {
public:
  using native_type = long long;

  IncarnationId()
    : value_(0)
  {
  }

  explicit IncarnationId(native_type value)
    : value_(value)
  {
    assert(value >= 0);
  }

  bool operator==(IncarnationId other) const
  {
    return (value_ == other.value_);
  }

  bool operator!=(IncarnationId other) const { return !(*this == other); }

  bool operator<(IncarnationId other) const { return (value_ < other.value_); }

  bool operator>(IncarnationId other) const { return (value_ > other.value_); }

  bool is_nil() const { return value_ == 0; }

  friend IncarnationId operator+(IncarnationId incarnation, native_type inc)
  {
    return IncarnationId(incarnation.value_ + inc);
  }

  friend IncarnationId operator-(IncarnationId incarnation, native_type dec)
  {
    return IncarnationId(incarnation.value_ - dec);
  }

  native_type get() const { return value_; }

  std::string to_string() const {
    return std::to_string(value_);
  }

private:
  native_type value_;
};

static inline std::ostream& operator<<(
  std::ostream& os, IncarnationId incarnation)
{
  return (os << incarnation.get());
}

} // namespace craft

#endif // CRAFT_INCARNATION_ID_HPP
