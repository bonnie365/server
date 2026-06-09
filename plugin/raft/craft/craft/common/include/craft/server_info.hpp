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

#ifndef CRAFT_SERVER_INFO_HPP
#define CRAFT_SERVER_INFO_HPP

#include "craft/address.hpp"
#include "craft/id.hpp"
#include "craft/state_id.hpp"
#include "craft/types.hpp"

#include "protocol.capnp.h"

#include <algorithm>
#include <set>

namespace craft {
class ServerInfo {
public:
  ServerInfo()
    : id_ {}
    , state_id_ {}
    , weight_ {}
    , role_ {}
    , address_ {}
    , min_log_index_ {}
    , position_ {}
    , leadership_priority_ {}
  {
  }
  ServerInfo(const Id& id, const StateId& state_id, int weight,
    const std::string& role, const Address& address,
    Index min_log_index, Index position, int leadership_priority)
    : id_(id)
    , state_id_(state_id)
    , weight_(weight)
    , role_(role)
    , address_(address)
    , min_log_index_ { min_log_index }
    , position_ {position }
    , leadership_priority_ { leadership_priority }
  {
    assert(!state_id_.is_nil());
    assert(!address.empty());
    assert(weight_ > 0); // Zero weight not allowed yet
  }

  const Id& id() const { return id_; }
  const StateId& state_id() const { return state_id_; }
  int weight() const { return weight_; }
  const std::string& role() const { return role_; }
  const Address& address() const { return address_; }
  Index min_log_index() const { return min_log_index_; }
  Index position() const { return position_; }
  int leadership_priority() const { return leadership_priority_; }

  bool operator<(const ServerInfo& other) const { return (id_ < other.id_); }

  bool operator==(const ServerInfo& other) const
  {
    return (id_ == other.id_
      && state_id_ == other.state_id_
      && weight_ == other.weight_
      && role_ == other.role_
      && address_ == other.address_
      && min_log_index_ == other.min_log_index_
      && position_ == other.position_
      && leadership_priority_ == other.leadership_priority_);
  }

  void write_capnp(craftp::ServerInfo::Builder&) const;
  void read_capnp(craftp::ServerInfo::Reader&);
  void print(std::ostream&) const;
  size_t in_mem_size() const { return sizeof(*this) + role_.size(); }

private:
  Id id_;
  StateId state_id_;
  int weight_;
  std::string role_;
  Address address_;
  Index min_log_index_;
  Index position_;
  int leadership_priority_;
};

using ServerInfoList = std::set<craft::ServerInfo>;

void write_capnp(const ServerInfoList&,
  ::capnp::List<craftp::ServerInfo, capnp::Kind::STRUCT>::Builder&);
ServerInfoList read_capnp(
  ::capnp::List<craftp::ServerInfo, capnp::Kind::STRUCT>::Reader);

std::ostream& operator<<(std::ostream& os, const ServerInfo& info);

static inline std::ostream& operator<<(
  std::ostream& os, const craft::ServerInfoList& servers)
{
  std::for_each(servers.begin(), servers.end(), [&os](auto s) {
    os << s;
    os << "\n";
  });
  return os;
}
} // namespace craft

#endif // CRAFT_SERVER_INFO_HPP
