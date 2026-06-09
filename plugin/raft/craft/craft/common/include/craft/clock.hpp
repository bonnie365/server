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

#pragma once
#ifndef CRAFT_CLOCK_HPP
#define CRAFT_CLOCK_HPP

#include <chrono>
#include <ostream>

namespace craft {

/** Clock type definitions. Use duration, rep and time point from
 * std::chrono::steady_clock. */
struct Clock
{
  using duration = std::chrono::steady_clock::duration;
  using Duration = duration;
  using rep = std::chrono::steady_clock::rep;
  using Rep = rep;
  using time_point = std::chrono::steady_clock::time_point;
  using TimePoint = time_point;

  using Seconds = std::chrono::seconds;
  using Milliseconds = std::chrono::milliseconds;
};

static inline std::ostream& operator<<(
  std::ostream& os, const Clock::time_point& tp)
{
  return (os << tp.time_since_epoch().count());
}

/** Return a string in format YYYY-MM-DD HH:MM:SS.SSSSSSSSS
 * with nanoseconds precision.
 *
 * @param tp System clock time point to format.
 * @return Formatted string.
 */
std::string format_timestamp(std::chrono::system_clock::time_point tp);

} // namespace craft

#endif // CRAFT_CLOCK_HPP
