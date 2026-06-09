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

/** @file capnp_handlers.hpp
 *
 * Field handlers for pretty printing common protocol messages.
 */

#ifndef CRAFT_CAPNP_HANDLERS_HPP
#define CRAFT_CAPNP_HANDLERS_HPP

namespace craft {

/** Initialize field handlers for common protocol messages (Events and Client RPCs). */
void init_capnp_handlers();

} // namespace craft

#endif // CRAFT_CAPNP_HANDLERS_HPP
