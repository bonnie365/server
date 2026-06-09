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

/** @file mraft/grastate.hpp

    A class representing grastate.dat file.
*/

#ifndef MRAFT_GRASTATE_HPP
#define MRAFT_GRASTATE_HPP

#include "craft/id.hpp"
#include "craft/persistent_store.hpp"
#include "craft/types.hpp"

namespace mraft {

class Grastate {
public:
  Grastate(craft::PersistentStore&);
  ~Grastate();

  /** Return true if the file exists */
  bool exists() const;
  /** Read whether it's safe to use the node for
      bootstrapping a new primary component. */
  bool read_safe_to_bootstrap() const;
  /** Issue a warning that the node is not safe
      for bootstrapping. */
  void warn_not_safe_to_bootstrap() const;

  /** Read node_id from the file. */
  craft::Id read_node_id() const;

  /** Read cluster_id. */
  craft::Id read_cluster_id() const;

  /** Read last event index. */
  craft::Index read_last_event_index() const;

  /** Read whether it's safe to recover the node from existing state. */
  bool read_safe_to_recover() const;

  /** Write state to the persistent store. */
  void write(const craft::Id& node_id, const craft::Id& cluster_id,
    bool safe_to_bootstrap, const craft::Index& last_event_index,
    bool safe_to_recover);

private:
  void write_file();
  void read_file_if_needed() const;
  void read_line(std::string line) const;
  craft::PersistentStore& m_store;
  // Whether the data is read from the persistent store.
  mutable bool m_read { false };
  mutable craft::Id m_cluster_id {};
  mutable craft::Id m_node_id {};
  mutable bool m_safe_to_bootstrap {};
  mutable craft::Index m_last_event_index {};
  mutable bool m_safe_to_recover { true };
};

} // namespace mraft

#endif /* MRAFT_GRASTATE_HPP */
