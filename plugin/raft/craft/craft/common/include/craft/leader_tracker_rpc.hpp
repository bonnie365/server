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

/** @file leader_tracker_rpc.hpp
 *
 * RPC message definitions for Leader Tracker.
 */

#ifndef LEADER_TRACKER_RPC_HPP
#define LEADER_TRACKER_RPC_HPP

#include "craft/leader_info.hpp"
#include "craft/rpc.hpp"
#include "craft/rpc_visitor.hpp"

#include "protocol.capnp.h"

#include <memory>

namespace craft {
class LeaderRequestCall
  : public Rpc,
    public std::enable_shared_from_this<LeaderRequestCall> {
public:
  LeaderRequestCall()
    : Rpc(Rpc::leader_request_call)
  {
  }
  LeaderRequestCall(const Id& id, const RpcId& rpc_id)
    : Rpc { Rpc::leader_request_call, id, rpc_id }
  {
  }
  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
};

class LeaderRequestResult
  : public Rpc,
    public std::enable_shared_from_this<LeaderRequestResult> {
public:
  LeaderRequestResult()
    : Rpc(Rpc::leader_request_result)
    , current_leader_()
  {
  }
  LeaderRequestResult(
    const Id& id, const RpcId& rpc_id, const LeaderInfo& current_leader)
    : Rpc(Rpc::leader_request_result, id, rpc_id)
    , current_leader_(current_leader)
  {
  }

  const LeaderInfo& current_leader() const { return current_leader_; }

  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
  LeaderInfo current_leader_;
};
} // namespace craft

#endif // LEADER_TRACKER_RPC_HPP
