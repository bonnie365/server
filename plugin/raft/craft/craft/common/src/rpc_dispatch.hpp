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

#ifndef CRAFT_RPC_DISPATCH_HPP
#define CRAFT_RPC_DISPATCH_HPP

#include "craft/io_service_handler.hpp"
#include "craft/ptree.hpp"
#include "craft/rpc_visitor.hpp"

#include "io_tracker.hpp"

#include <boost/container/flat_set.hpp>
#include <boost/container/small_vector.hpp>
#include <boost/circular_buffer.hpp>
#include <boost/container/flat_map.hpp>

#include <deque>
#include <functional>


namespace craft {

class RpcDispatch {
public:
  RpcDispatch(IoTracker& io_tracker);
  ~RpcDispatch();
  RpcDispatch(const RpcDispatch&) = delete;
  RpcDispatch& operator=(const RpcDispatch&) = delete;
  /**
   * Register a handler function object. After registration,
   * all seen RPC messages with destination matching to id
   * are dispatched via provided function. The caller must guarantee
   * that the provided function object stays valid until
   * deregister_handler() with matching id and type is called.
   *
   * The user can register either RPC handler or batch handler given single
   * id/type combination.
   *
   * @param id ID of the RPC handler object.
   * @param type Type of the RPC to be dispatched to given handler.
   * @param fn Handler function object.
   *
   * @throw RuntimeError if handler was already registered.
   */
  void register_handler(
    const Id& id, Rpc::type_id type, IoServiceHandler::rpc_handler_func fn);

  /**
   * Deregister handler function object. After this call no more
   * RPCs are dispatched via function object which was provided
   * via register_handler().
   *
   * @param id ID of the RPC handler object.
   * @param type Type of the RPC.
   *
   * @throw RuntimeError if no matching handler was not
   *        registered before this call.
   */
  void deregister_handler(const Id& id, const Rpc::type_id type);

  /**
   * Deliver the @p rpc message to registered handlers.
   *
   * @param target_id Target of the RPC.
   * @param rcp RPC to be dispatched.
   */
  void deliver(const Id& target_id, const std::shared_ptr<const Rpc>& rpc);

  /**
   * Return true if handler is registered for (id, type_id).
   */
  bool contains(const Id& id, Rpc::type_id type_id) const;

  using handler_map = boost::container::flat_map<std::pair<Id, Rpc::type_id>,
    IoServiceHandler::rpc_handler_func>;

  const handler_map& handlers() const { return handlers_; }

private:
  handler_map handlers_{};
  IoTracker& io_tracker_;
};
} // namespace craft

#endif // CRAFT_RPC_DISPATCH_HPP
