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

/** @file endpoints.hpp
 *
 * REST handshake endpoint paths exposed by the v1 protocol family.
 *
 * These paths are part of the wire-level API and are documented in
 * docs/capnp_protocol_v1.md. Both servers (which register them) and
 * clients (which target them) reference these constants.
 */

#ifndef CRAFT_ENDPOINTS_HPP
#define CRAFT_ENDPOINTS_HPP

namespace craft::endpoint {

/** Cluster RPC handshake endpoint. */
constexpr const char* rpc = "/0/rpc";

/** Log server streaming handshake endpoint. */
constexpr const char* log = "/0/log";

/** State Snapshot Transfer handshake endpoint. */
constexpr const char* sst = "/0/sst";

} // namespace craft::endpoint

#endif // CRAFT_ENDPOINTS_HPP
