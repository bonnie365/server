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

//
//
//

#pragma once
#ifndef CRAFT_RPC_HPP
#define CRAFT_RPC_HPP

#include "craft/buffered_output_stream.hpp"
#include "craft/const_buffer.hpp"
#include "craft/id.hpp"
#include "craft/buffer.hpp"
#include "craft/message_frame.hpp"
#include "craft/types.hpp"
#include "craft/rpc_id.hpp"

#include "protocol.capnp.h"

#include <cassert>
#include <sys/uio.h>
#include <capnp/compat/json.h>

#include <map>
#include <memory>
#include <vector>

namespace craft {
// Forward declarations
class RpcVisitor;

class Rpc {
public:
  /**
   * RPC type identifiers.
   *
   * Note that these identifiers must not be changed because they
   * are part of the handler discovery protocol and sent over the
   * wire.
   */
  typedef enum : uint8_t {
    // Server - server
    append_entries_call = 0,
    append_entries_result = 1,
    request_vote_call = 2,
    request_vote_result = 3,
    pre_vote_call = 4,
    pre_vote_result = 5,

    // Admin - server
    register_admin_call = 20,
    register_admin_result = 21,
    unregister_admin_call = 22,
    unregister_admin_result = 23,
    admin_command_call = 28,
    admin_command_result = 29,

    // Client - server
    register_client_call = 60,
    register_client_result = 61,
    unregister_client_call = 62,
    unregister_client_result = 63,
    client_request_call = 64,
    client_request_result = 65,
    client_config_call = 66,
    client_config_result = 67,
    // Client - server (lightweight)
    client_feedback_call = 68,

    // Leader tracker - server
    leader_request_call = 80,
    leader_request_result = 81,

    // Reserved for unit testing
    fake = 100,

    // Capnproto serialization limit
    max_id = 255
  } type_id;

  static const char* type_str(Rpc::type_id type);

  virtual void accept(RpcVisitor&) const = 0;

  /** Return RPC message type. */
  type_id type() const { return type_; }
  /** Return message frame type. */
  virtual MessageFrame::Type message_frame_type() const
  {
    return MessageFrame::Type::rpc;
  }
  /** Return source of RPC message. */
  Id id() const { return id_; }
  /** Return reference to RPC call identifier. */
  const RpcId& rpc_id() const { return rpc_id_; }
  /**
   * Write the message into buffered_output_stream with capnp
   * serialization.
   */
  void write_capnp(craftp::Rpc::Builder&) const;

  /**
   * Read a message by using capnp MessageReader.
   *
   * @throw craft::invalid_argmument is the message could
   *        not be read.
   */
  void read_capnp(craftp::Rpc::Reader&);

  /**
   * Write the message into buffer using the appropriate protocol
   * (craftp::Rpc or craftp::InternalRpc) based on message type.
   */
  virtual void write_buffer(Buffer& buffer) const;

  /**
   * Print rpc into ostream
   */
  virtual void print(std::ostream& os) const;

  Rpc(type_id type)
    : type_(type)
    , id_()
    , rpc_id_()
  {
  }

  Rpc(type_id type, const Id& id, const RpcId& rpc_id)
    : type_(type)
    , id_(id)
    , rpc_id_(rpc_id)
  {
  }

  virtual ~Rpc() = default;

  /** Helper method for downcasting. */
  template <class C>
  const C& cast_to() const
  {
    return dynamic_cast<const C&>(*this);
  }
private:
  virtual void do_write_capnp(craftp::Rpc::Builder&) const = 0;
  virtual void do_read_capnp(craftp::Rpc::Reader&) = 0;
  // Delete default constructor to detect if derived class ctor fails to
  // call appropriate ctor
  Rpc() = delete;

  Rpc(const Rpc&) = delete;
  Rpc& operator=(const Rpc&) = delete;

  type_id type_; // RPC message type
protected:
  Id id_;        // Source identifier
  RpcId rpc_id_; // RPC call identifier
};

std::shared_ptr<const Rpc> read_rpc(craftp::Rpc::Reader&);
std::shared_ptr<const Rpc> read_rpc(const ConstBuffer&);

class RpcReader {
public:
  virtual ~RpcReader() = default;
  virtual std::shared_ptr<const Rpc> read(const ConstBuffer& buf,
   MessageFrame::Type message_type) const;
private:
  std::shared_ptr<const Rpc> read(craftp::Rpc::Reader& reader) const
  {
    return read_rpc(reader);
  }
};

static inline std::ostream& operator<<(std::ostream& os, const Rpc& rpc)
{
  rpc.print(os);
  return os;
}
} // namespace craft

#endif // CRAFT_RPC_HPP
