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

/** @file cluster_name.hpp
 *
 * This file contains functions related to cluster name.
 */


#ifndef CRAFT_CLUSTER_NAME_HPP
#define CRAFT_CLUSTER_NAME_HPP

#include <optional>
#include <string>

namespace craft {

/** Validate cluster name.
 * Allowed characters: a-z, A-Z, 0-9, ., -, _
 * Allowed length: 1 (min) - 64 (max)
 */
bool is_valid_cluster_name(const std::string& name);

/**
 * Validate that a received cluster name matches a local cluster name,
 * following the below conditions:
 */
bool validate_cluster_name_match(
  const std::string& received,
  const std::optional<std::string>& local);

} // namespace craft

#endif // CRAFT_CLUSTER_NAME_HPP
