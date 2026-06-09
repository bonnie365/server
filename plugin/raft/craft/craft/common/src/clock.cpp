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

#include "craft/clock.hpp"


/* gmtime_r */
#ifndef __USE_POSIX
#define __USE_POSIX
#endif
#include <time.h>

#include <iomanip>
#include <sstream>

std::string craft::format_timestamp(std::chrono::system_clock::time_point tp)
{
  std::ostringstream oss;
  std::time_t now = tp.time_since_epoch().count();
  std::time_t time = now / 1000000000;
  std::tm tm;
  gmtime_r(&time, &tm);
  char buffer[64];
  strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &tm);
  oss << buffer << "." << std::setw(9) << std::setfill('0') << (now % 1000000000);
  return oss.str();
}
