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

#include "craft/client_info.hpp"
#include "craft/capnp_helpers.hpp"

craft::ClientInfoList::const_iterator craft::find(
  const ClientInfoList& clients, const Id& client_id)
{
  return std::find_if(clients.begin(), clients.end(),
    [&client_id](const auto& val) { return val.id() == client_id; });
}

void craft::ClientInfo::write_capnp(craftp::ClientInfo::Builder& builder) const
{
  builder.setId(id_reader(id_));
  builder.setIncarnation(incarnation_.get());
  builder.setStateId(state_id_reader(state_id_));
  builder.setSessionToken(session_token_.get());
  builder.setSessionTimeoutMs(
    std::chrono::duration_cast<std::chrono ::milliseconds>(session_timeout_)
      .count());
  if (! meta_.empty()) {
    builder.setAppMeta(data_reader(meta_));
  }
  builder.setCapResultReconstruction(
    capabilities_ & Capabilities::result_reconstruction);
}

void craft::ClientInfo::read_capnp(craftp::ClientInfo::Reader& reader)
{
  id_ = read_id(reader.getId());
  incarnation_ = IncarnationId { reader.getIncarnation() };
  state_id_ = read_state_id(reader.getStateId());
  session_token_ = reader.getSessionToken();
  session_timeout_ = std::chrono::milliseconds(reader.getSessionTimeoutMs());
  if (reader.hasAppMeta()) {
    meta_ = craft::read_data(reader.getAppMeta());
  }
  capabilities_ = reader.getCapResultReconstruction()
    ? Capabilities::result_reconstruction
    : 0;
}

void craft::ClientInfo::print(std::ostream& os) const
{
  pretty_print_helper<craftp::ClientInfo>(
    os, [this](auto builder) { write_capnp(builder); });
}

std::ostream& craft::operator<<(std::ostream& os, const ClientInfo& info)
{
  info.print(os);
  return os;
}

void craft::write_capnp(const ClientInfoList& servers,
  ::capnp::List<craftp::ClientInfo, capnp::Kind::STRUCT>::Builder& root)
{
  capnp::uint idx = 0;
  std::for_each(
    servers.begin(), servers.end(), [&root, &idx](const auto& server) {
      auto builder = root[idx];
      server.write_capnp(builder);
      ++idx;
    });
}

craft::ClientInfoList craft::read_capnp(
  ::capnp::List<craftp::ClientInfo, capnp::Kind::STRUCT>::Reader root)
{
  ClientInfoList ret;
  for (auto reader : root) {
    ClientInfo s;
    s.read_capnp(reader);
    ret.insert(s);
  }
  return ret;
}
