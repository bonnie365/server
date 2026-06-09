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

#include "craft/server_info.hpp"

#include "craft/buffer.hpp"
#include "craft/capnp_helpers.hpp"

namespace {
craftp::ServerInfo::Role role_reader(const std::string& role)
{
  if (role == "leader")
    return craftp::ServerInfo::Role::LEADER;
  if (role == "candidate")
    return craftp::ServerInfo::Role::CANDIDATE;
  if (role == "follower")
    return craftp::ServerInfo::Role::FOLLOWER;
  return craftp::ServerInfo::Role::FOLLOWER;
}

std::string role_reader(craftp::ServerInfo::Role role)
{
  if (role == craftp::ServerInfo::Role::LEADER)
    return "leader";
  if (role == craftp::ServerInfo::Role::CANDIDATE)
    return "candidate";
  if (role == craftp::ServerInfo::Role::FOLLOWER)
    return "follower";
  return "follower";
}

} // namespace

void craft::ServerInfo::write_capnp(craftp::ServerInfo::Builder& builder) const
{
  builder.setId(id_reader(id_));
  builder.setStateId(state_id_reader(state_id_));
  builder.setWeight(weight_);
  builder.setRole(role_reader(role_));
  auto address_builder = builder.initAddress();
  address_builder.setIp(address_.ip().to_string());
  address_builder.setPort(address_.port());
  builder.setMinLogIndex(min_log_index_.get());
  builder.setPosition(position_.get());
  builder.setLeadershipPriority(leadership_priority_);
}

void craft::ServerInfo::read_capnp(craftp::ServerInfo::Reader& reader)
{
  id_ = read_id(reader.getId());
  state_id_ = read_state_id(reader.getStateId());
  weight_ = reader.getWeight();
  role_ = role_reader(reader.getRole());
  address_
    = Address { reader.getAddress().getIp(), reader.getAddress().getPort() };
  min_log_index_ = reader.getMinLogIndex();
  position_ = reader.getPosition();
  leadership_priority_ = reader.getLeadershipPriority();
}

void craft::ServerInfo::print(std::ostream& os) const
{
  pretty_print_helper<craftp::ServerInfo>(
    os, [this](auto builder) { write_capnp(builder); });
}

std::ostream& craft::operator<<(std::ostream& os, const ServerInfo& info)
{
  info.print(os);
  return os;
}

void craft::write_capnp(const ServerInfoList& servers,
  ::capnp::List<craftp::ServerInfo, capnp::Kind::STRUCT>::Builder& root)
{
  capnp::uint idx = 0;
  std::for_each(
    servers.begin(), servers.end(), [&root, &idx](const auto& server) {
      auto builder = root[idx];
      server.write_capnp(builder);
      ++idx;
    });
}

craft::ServerInfoList craft::read_capnp(
  ::capnp::List<craftp::ServerInfo, capnp::Kind::STRUCT>::Reader root)
{
  ServerInfoList ret;
  for (auto reader : root) {
    ServerInfo s;
    s.read_capnp(reader);
    ret.insert(s);
  }
  return ret;
}
