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

/** @file leader_info.hpp
 *
 * A lightweight struct containing leader info, intended to be used
 * by result messages returning current leader.
 */

#ifndef CRAFT_LEADER_INFO_HPP
#define CRAFT_LEADER_INFO_HPP

#include "craft/address.hpp"
#include "craft/id.hpp"
#include "craft/types.hpp"

#include <iosfwd>
#include <string>

namespace craft {
class LeaderInfo {
public:
  LeaderInfo()
    : id_()
    , address_()
    , term_()
  {
  }
  LeaderInfo(const Id& id, const Address& address, Term term)
    : id_(id)
    , address_(address)
    , term_(term)
  {
  }
  const Id& id() const { return id_; }
  const Address address() const { return address_; }
  Term term() const { return term_; }

  bool operator==(const LeaderInfo& other) const
  {
    return id_ == other.id_ && address_ == other.address_ && term_ == other.term_;
  }
private:
  Id id_;
  Address address_;
  Term term_;
};

std::ostream& operator<<(std::ostream& os, const craft::LeaderInfo&);
} // namespace craft

#endif // CRAFT_LEADER_INFO_HPP
