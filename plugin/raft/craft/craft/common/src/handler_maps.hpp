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

// Helper class to separate handlers according to their roles
// and to find appropriate handler based on RPC type.

#pragma once
#ifndef CRAFT_OBSERVER_MAPS_HPP
#define CRAFT_OBSERVER_MAPS_HPP

#include "craft/io_service_handler.hpp"
#include "craft/rpc.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <mutex>
#include <queue>

namespace craft {
class handler_maps {
public:
  using connection_handler_set
    = std::set<std::shared_ptr<IoServiceConnectionHandler>>;
  handler_maps()
    : connection_handlers_()
  {
  }

  void insert(const std::shared_ptr<IoServiceConnectionHandler>&);
  void erase(const std::shared_ptr<IoServiceConnectionHandler>&);
  template <class F> void for_each_connection_handler(F func)
  {
    std::for_each(std::begin(connection_handlers_),
      std::end(connection_handlers_),
      [&func](const auto& handler) { func(handler); });
  }

  void clear() {
    connection_handlers_.clear();
  }
private:
  connection_handler_set connection_handlers_;
};
} // namespace craft

#endif // CRAFT_OBSERVER_MAPS_HPP
