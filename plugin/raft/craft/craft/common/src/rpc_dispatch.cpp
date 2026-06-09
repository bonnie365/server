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

#include "rpc_dispatch.hpp"

#include "craft/ptree.hpp"


craft::RpcDispatch::RpcDispatch(IoTracker& io_tracker)
  : io_tracker_(io_tracker)
{}

craft::RpcDispatch::~RpcDispatch() = default;

void craft::RpcDispatch::register_handler(
  const Id& id, craft::Rpc::type_id type, IoServiceHandler::rpc_handler_func fn)
{
  LOG_DEBUG_F("rpc_dispatch") << "register_handler: " << id << " " << type;
  if (!handlers_.insert(std::make_pair(std::make_pair(id, type), std::move(fn)))
         .second) {
    CRAFT_RUNTIME_ERROR("Handler already registered for " << id << " " << type);
  }
}

void craft::RpcDispatch::deregister_handler(
  const Id& id, const craft::Rpc::type_id type)
{
  LOG_DEBUG_F("rpc_dispatch") << "deregister_handler: " << id << " " << type;
  if (!handlers_.erase(std::make_pair(id, type))) {
    throw RuntimeError("Handler was not registered");
  }
}

void craft::RpcDispatch::deliver(
  const Id& target_id, const std::shared_ptr<const Rpc>& rpc)
{
  assert(rpc);
  auto handler { handlers_.find(std::make_pair(target_id, rpc->type())) };
  if (handler != handlers_.end()) {
    auto fn = handler->second;
    fn(rpc);
    io_tracker_.record_rpc(rpc);
  }
  else {
    LOG_DEBUG_F("rpc_dispatch") << "No handler for " << *rpc;
  }
}

bool craft::RpcDispatch::contains(
  const Id& id, craft::Rpc::type_id type_id) const
{
  return (handlers_.find(std::make_pair(id, type_id)) != handlers_.end());
}
