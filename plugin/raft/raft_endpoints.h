/* Copyright (c) 2026 MariaDB Corporation.

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef RAFT_ENDPOINTS_H
#define RAFT_ENDPOINTS_H

#include <optional>

#include "craft/address.hpp"
#include "craft/cluster_io_service.hpp"

/*
  Keeps a node's two address concepts separate:
    advertised - what peers connect to (from wsrep_node_address); written into
                 protocol messages, never bound.
    bind       - the local interface sockets bind to (from raft-bind-address;
                 empty -> wildcard). Acceptor bind target and outgoing source.
  Each has a server and an SST endpoint (same host, different ports); advertised
  and bind share the same port.
*/
class Raft_endpoints
{
public:
  /*
    Derive endpoints from node_address (advertised; host[:port], a name is
    resolved via io_service) and bind_address (raft-bind-address; bare local IP,
    empty -> wildcard) with the given default ports. Throws craft::InvalidArgument
    on an invalid bind_address.
  */
  static Raft_endpoints from_config(craft::ClusterIoService &io_service,
                                    const char *node_address,
                                    const char *bind_address,
                                    unsigned short server_port,
                                    unsigned short sst_port);

  /*
    Validate raft-bind-address: empty (wildcard) or a bare local IP. Throws
    craft::InvalidArgument on a port, a non-numeric value, or an address not on a
    local interface (checked with an ephemeral-port test bind).
  */
  static void validate_bind_address(const char *bind_address);

  /*
    Outgoing source bind from raft-bind-address: the bind IP with port 0, or
    nullopt when unset (OS routes). Resolution-free, so it can seed
    ClusterIoServiceParams.bind_address before the ClusterIoService is built.
    Validates via validate_bind_address().
  */
  static std::optional<craft::Address> source_bind(const char *bind_address);

  craft::Address advertised_server;
  craft::Address advertised_sst;
  craft::Address bind_server;
  craft::Address bind_sst;
};

#endif /* RAFT_ENDPOINTS_H */
