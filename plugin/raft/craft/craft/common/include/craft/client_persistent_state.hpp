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

#ifndef CRAFT_CLIENT_PERSISTENT_STATE_HPP
#define CRAFT_CLIENT_PERSISTENT_STATE_HPP

#include "craft/incarnation_id.hpp"
#include "persistent_store.hpp"

#include "craft/id.hpp"

namespace craft {
class ClientPersistentState {
public:
  ClientPersistentState(
    PersistentStore& persistent_store, const std::string& section)
    : persistent_store_(persistent_store)
    , section_(section)
    , id_()
    , incarnation_()
  {
  }
  ClientPersistentState(const ClientPersistentState&) = delete;
  ClientPersistentState operator=(const ClientPersistentState&) = delete;

  void read();
  void write(const Id& id, IncarnationId incarnation);

  const Id& id() const { return id_; }
  IncarnationId incarnation() const { return incarnation_; }

private:
  PersistentStore& persistent_store_;
  std::string section_;
  Id id_;
  IncarnationId incarnation_;
};
} // namespace craft

#endif // CRAFT_CLIENT_PERSISTENT_STATE_HPP
