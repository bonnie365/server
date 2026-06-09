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

/** @file source_location.hpp
 *
 * A helper class to represent source code location information.
 * If available, this is typedef from TR1 source_location.
 */

#ifndef CRAFT_SOURCE_LOCATION_HPP
#define CRAFT_SOURCE_LOCATION_HPP

#if defined(HAVE_SOURCE_LOCATION)
#include <source_location>
#elif defined(HAVE_EXPERIMENTAL_SOURCE_LOCATION)
#include <experimental/source_location>
#else
#error No source_location implementation available.
#endif

namespace craft {
#if defined(HAVE_SOURCE_LOCATION)
using source_location = std::source_location;
#elif defined(HAVE_EXPERIMENTAL_SOURCE_LOCATION)
using source_location = std::experimental::source_location;
#endif
} // namespace craft

#endif // CRAFT_SOURCE_LOCATION_HPP
