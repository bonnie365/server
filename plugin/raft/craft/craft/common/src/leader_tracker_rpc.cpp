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

#include "craft/leader_tracker_rpc.hpp"

#include "craft/capnp_helpers.hpp"

#include <capnp/serialize-packed.h>
#include <kj/exception.h>

/*
 * Leader request call
 */
void craft::LeaderRequestCall::do_write_capnp(craftp::Rpc::Builder& root) const
{
  auto builder = root.initLeaderRequestCall();
  builder.setSource(id_reader(id_));
  builder.setRpcSeqno(rpc_id_.seqno().get());
}

void craft::LeaderRequestCall::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getLeaderRequestCall();
  id_ = craft::read_id(reader.getSource());
  rpc_id_ = RpcId { id_, reader.getRpcSeqno() };
}

/*
 * Leader request result
 */
void craft::LeaderRequestResult::do_write_capnp(
  craftp::Rpc::Builder& root) const
{
  auto builder = root.initLeaderRequestResult();
  builder.setSource(id_reader(id_));
  builder.setRpcSource(id_reader(rpc_id_.id()));
  builder.setRpcSeqno(rpc_id_.seqno().get());
  auto leader_builder = builder.getLeaderInfo();
  write_leader_info(current_leader_, leader_builder);
}

void craft::LeaderRequestResult::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getLeaderRequestResult();
  id_ = craft::read_id(reader.getSource());
  rpc_id_
    = RpcId { craft::read_id(reader.getRpcSource()), RpcSeqno(reader.getRpcSeqno()) };
  if (reader.hasLeaderInfo()) {
    current_leader_ = read_leader_info(reader.getLeaderInfo());
  }
}
