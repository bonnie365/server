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

#include "craft/certifier.hpp"

#include <ostream>

std::ostream& craft::operator<<(std::ostream& os, enum Certifier::result result)
{
  using cr = craft::Certifier::result;
  switch (result) {
  case cr::success:
    os << "success";
    break;
  case cr::conflict:
    os << "conflict";
    break;
  case cr::reject:
    os << "reject";
    break;
  case cr::skip:
    os << "skip";
    break;
  case cr::none:
    os << "none";
    break;
  default:
    os << "unknown";
    break;
  }
  return os;
}
