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

/** @file state_id.hpp
 * @brief State ID retrieval
 *
 * State ID is used to identify the state of the node. The state
 * consists of UUID, which is created when the state ID is queried
 * for the first time.
 */

#include "craft/state_id.hpp"

namespace mraft {
/** Get unique state ID for the node. Creates a new one if it does not exist.
  * @param data_dir Data directory
  * @param file_name File name
  */
craft::StateId get_state_id(
  const std::string& data_dir, const std::string& file_name);
} // namespace mraft
