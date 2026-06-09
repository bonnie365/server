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

#pragma once
#ifndef CRAFT_RPC_ID_HPP
#define CRAFT_RPC_ID_HPP

#include "id.hpp"
#include "monotonic_integer.hpp"

#include <iosfwd>
#include <tuple> // std::tie

namespace craft {

using RpcSeqno = MonotonicInteger<long long>;

// RPC identifier to match requests and responses
class RpcId {
public:
  RpcId()
    : id_()
    , seqno_()
  {
  }

  RpcId(const Id& id, RpcSeqno seqno)
    : id_(id)
    , seqno_(seqno)
  {
  }
  const Id& id() const { return id_; }
  RpcSeqno seqno() const { return seqno_; }

  bool operator<(const RpcId& other) const
  {
    return (std::tie(id_, seqno_) < std::tie(other.id_, other.seqno_));
    // return (id_ < other.id_
    //         || (id_ == other.id_ && seqno_ < other.seqno_));
  }

  bool operator>(const RpcId& other) const
  {
    return (std::tie(id_, seqno_) > std::tie(other.id_, other.seqno_));
  }
  bool operator==(const RpcId& other) const
  {
    return (seqno_ == other.seqno_ && id_ == other.id_);
  }
  bool operator!=(const RpcId& other) const { return !(*this == other); }

  bool is_nil() const { return *this == nil(); }

  static RpcId nil() { return RpcId(); }

private:
  Id id_;
  RpcSeqno seqno_;
};

std::ostream& operator<<(std::ostream& os, const RpcId& rpc_id);
} // namespace craft

#endif // CRAFT_RPC_ID_HPP
