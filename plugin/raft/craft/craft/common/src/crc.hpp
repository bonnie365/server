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
#ifndef CRAFT_CRC_HPP
#define CRAFT_CRC_HPP

#include <cstddef>
#include <string>

namespace craft {
class crc32c {
public:
  static constexpr size_t bit_count = 32;
  static constexpr unsigned int truncated_polynomial = 0x1EDC6F41;
  static constexpr unsigned int initial_remainder = 0xFFFFFFFF;
  static constexpr unsigned int final_xor = 0xFFFFFFFF;
  crc32c()
    : checksum_(initial_remainder)
  {
  }
  void process_bytes(const void* buffer, size_t byte_count);
  unsigned int checksum() const;
  void reset() { checksum_ = initial_remainder; }
  static std::string detail();

private:
  unsigned int checksum_;
};
} // namespace craft

#endif // CRAFT_CRC_HPP
