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

#include "craft/capnp_handlers.hpp"
#include "craft/capnp_helpers.hpp"
#include "protocol.capnp.h"

namespace {

template <class RpcType>
static void add_call_id_handler(::capnp::JsonCodec& json)
{
  craft::add_capnp_field_handler<RpcType>(json, "source", craft::get_id_handler());
}

template <class RpcType>
static void add_call_state_id_handler(::capnp::JsonCodec& json)
{
  craft::add_capnp_field_handler<RpcType>(json, "stateId", craft::get_state_id_handler());
}

template <class RpcType>
static void add_result_id_handler(::capnp::JsonCodec& json)
{
  craft::add_capnp_field_handler<RpcType>(json, "source", craft::get_id_handler());
  craft::add_capnp_field_handler<RpcType>(json, "rpcSource", craft::get_id_handler());
}

static void init_client_rpc_field_handlers(::capnp::JsonCodec& json)
{
  using namespace craft;

  // RegisterClient RPC
  add_call_id_handler<craftp::RegisterClientCall>(json);
  add_call_state_id_handler<craftp::RegisterClientCall>(json);
  add_result_id_handler<craftp::RegisterClientResult>(json);

  // DeregisterClient RPC
  add_call_id_handler<craftp::DeregisterClientCall>(json);
  add_call_state_id_handler<craftp::DeregisterClientCall>(json);
  add_result_id_handler<craftp::DeregisterClientResult>(json);

  // ClientRequest RPC
  add_call_id_handler<craftp::ClientRequestCall>(json);
  add_call_state_id_handler<craftp::ClientRequestCall>(json);
  add_capnp_field_handler<craftp::ClientRequestCall>(json, "proximateServer", get_id_handler());
  add_result_id_handler<craftp::ClientRequestResult>(json);

  // ClientConfig RPC
  add_call_id_handler<craftp::ClientConfigCall>(json);
  add_call_state_id_handler<craftp::ClientConfigCall>(json);
  add_capnp_field_handler<craftp::ClientConfigCall>(json, "proximateServer", get_id_handler());
  add_result_id_handler<craftp::ClientConfigResult>(json);

  // LeaderRequest RPC
  add_call_id_handler<craftp::LeaderRequestCall>(json);
  add_result_id_handler<craftp::LeaderRequestResult>(json);
}

static void init_event_field_handlers(::capnp::JsonCodec& json)
{
  using namespace craft;

  // Event
  add_capnp_field_handler<craftp::Event>(json, "sourceId", get_id_handler());
  add_capnp_field_handler<craftp::Event>(json, "createdAt", get_created_at_handler());

  // CcEvent - Info structs
  add_capnp_field_handler<craftp::AdminInfo>(json, "id", get_id_handler());
  add_capnp_field_handler<craftp::AdminInfo>(json, "stateId", get_state_id_handler());

  add_capnp_field_handler<craftp::ClientInfo>(json, "id", get_id_handler());
  add_capnp_field_handler<craftp::ClientInfo>(json, "stateId", get_state_id_handler());

  add_capnp_field_handler<craftp::ServerInfo>(json, "id", get_id_handler());
  add_capnp_field_handler<craftp::ServerInfo>(json, "stateId", get_state_id_handler());

  // LeaderInfo
  add_capnp_field_handler<craftp::LeaderInfo>(json, "id", get_id_handler());

  // RequestEvent
  add_capnp_field_handler<craftp::RequestEvent>(json, "proximateServer", get_id_handler());

  // ClientConfigEvent
  add_capnp_field_handler<craftp::ClientConfigEvent::Desync>(json, "clientId", get_id_handler());
  add_capnp_field_handler<craftp::ClientConfigEvent::Resync>(json, "clientId", get_id_handler());
}

static void init_service_field_handlers(::capnp::JsonCodec& json)
{
  using namespace craft;
  add_capnp_field_handler<craftp::Service>(json, "id", get_id_handler());
}

} // namespace

void craft::init_capnp_handlers()
{
  static bool once = false;
  if (once)
    return;
  once = true;

  // Initialize base handlers first
  init_field_handlers();

  auto& json = get_json_codec();
  init_client_rpc_field_handlers(json);
  init_event_field_handlers(json);
  init_service_field_handlers(json);
}
