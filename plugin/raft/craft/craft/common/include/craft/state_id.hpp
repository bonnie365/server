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

/** @file state_id.hpp
 *
 * This file contains declarations for StateId. StateId represents
 * an unique identifier associated to instantiated durable state.
 * A new StateId is created every time the durable state is
 * created first time, so it uniquely identifies each instance.
 */

#ifndef CRAFT_STATE_ID_HPP
#define CRAFT_STATE_ID_HPP

#include "craft/byte.hpp"
#include "craft/const_buffer.hpp"

#include <iosfwd>
#include <string>

namespace craft {

/** @class StateId
 *
 * StateId represents an unique identifier associated to one
 * particular durable state.
 */
class StateId {
public:
  /** Construct a new StateId. The constructed state is equivalent
   * of all zeros in binary representation. */
  StateId();
  /** Construct a new StateId from given string. The valid input is one of
   * created by to_string() member call. */
  StateId(const std::string&);
  /** Construct a new StateId from given binary data. The size must be
   * equivalent to binary representation data size. */
  StateId(const void* ptr, size_t size);

  /** Return binary data representing the StateId. */
  constexpr const Byte* data() const { return data_; }
  /** Return data size of the binary data representation. */
  constexpr size_t size() const { return sizeof(data_); }

  /** Create random StateId. */
  static StateId random();

  /** Check whether the StateId is equivalent of default constructed
   * one, i.e. all zeros. */
  bool is_nil() const { return *this == StateId(); }

  /** Return string representation of the StateId. */
  std::string to_string() const;

  /** Equality operator. */
  bool operator==(const StateId& other) const
  {
    return memcmp(data_, other.data_, size()) == 0;
  }
  /** Ineqaulity operator. */
  bool operator!=(const StateId& other) const
  {
    return ! (*this == other);
  }
private:
  Byte data_[16];
};

std::ostream& operator<<(std::ostream& os, const StateId& state_id);

} /* namespace craft */

#endif /* CRAFT_STATE_ID_HPP */
