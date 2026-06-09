/*
 * Copyright (C) 2026 MariaDB plc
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
#ifndef CRAFT_IO_SERVICE_CONNECTION_POLICY_HPP
#define CRAFT_IO_SERVICE_CONNECTION_POLICY_HPP

namespace craft {

class ServiceList;

/**
 * Pluggable policy consulted by the IO service when a newly-
 * established connection is about to advertise services whose ids
 * already appear on a connection of the opposite direction. The IO
 * service performs only the structural overlap detection and asks
 * the policy what to do; the policy applies whatever semantic rule
 * it cares about (service-type filtering, identity comparison,
 * etc.) and returns a verdict.
 */
class IoServiceConnectionPolicy {
public:
  virtual ~IoServiceConnectionPolicy() = default;

  /**
   * Verdict returned to the IO service.
   *
   * - admit: take no action; both connections may coexist.
   *
   * - close_new: the IO service closes the new connection's TCP
   *   socket and does not insert it into the established map.
   *
   * - close_existing: the IO service inserts the new connection
   *   into its map and then closes the overlapping opposite-
   *   direction connection(s). The teardown of the closed
   *   connection sees the new connection as a sibling and
   *   suppresses on_disconnect for services that the new
   *   connection re-provides.
   */
  enum class Decision { admit, close_new, close_existing };

  /**
   * Called when at least one service in new_services shares an id
   * with a service already provided on the opposite-direction
   * map. The policy decides the verdict from the parameters and
   * any state it owns.
   *
   * @param new_services       Services being added by the
   *                           in-progress connection update.
   *
   * @param matching_services  Union of the ServiceLists of all
   *                           opposite-direction connections whose
   *                           service ids overlap with new_services.
   *
   * @param incoming_is_outbound  True when the new connection was
   *                           initiated locally, false when it was
   *                           accepted from a peer.
   */
  virtual Decision on_new_connection(const ServiceList& new_services,
    const ServiceList& matching_services, bool incoming_is_outbound)
    = 0;
};

} // namespace craft

#endif // CRAFT_IO_SERVICE_CONNECTION_POLICY_HPP
