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

#include "craft/const_buffer.hpp"

#include <iomanip>
#include <ostream>

// Write the content of the buffer to the stream in hex format.
std::ostream& craft::operator<<(std::ostream& os, const ConstBuffer& buf)
{
  const Byte* data = buf.data();
  for (size_t i = 0; i < buf.size(); ++i) {
    os << std::hex << std::setw(2) << std::setfill('0')
       << static_cast<unsigned int>(data[i]);
  }
  return os;
}
