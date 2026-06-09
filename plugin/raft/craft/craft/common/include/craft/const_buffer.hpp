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

/** @file const_buffer.hpp
 *
 * @brief Lighweight helper class to point into buffer of
 *        bytes.
 */

#ifndef CRAFT_INCLUDE_CRAFT_CONST_BUFFER_HPP
#define CRAFT_INCLUDE_CRAFT_CONST_BUFFER_HPP

#include "craft/buffer.hpp"
#include "craft/byte.hpp"

#include <cstddef>

namespace craft {
class ConstBuffer {
public:
  /**
   * @brief Construct an empty buffer.
   */
  constexpr ConstBuffer()
    : data_()
    , size_()
  {
  }
  ConstBuffer(const Buffer& buf)
    : data_(buf.data())
    , size_(buf.size())
  {
  }

  /**
   * @brief Construct a buffer from a raw data and its size.
   */
  ConstBuffer(const Byte* data, size_t size)
    : data_(data)
    , size_(size)
  {
  }


  /**
   * @brief Get the raw data pointer.
   */
  const char* data() const { return data_; }

  /**
   * @brief Get the size of the buffer.
   */
  size_t size() const { return size_; }

  /**
   * @brief Check if the buffer is empty.
   */
  bool empty() const { return size_ == 0; }

  /**
   * @brief Compare two buffers.
   */
  bool operator==(const ConstBuffer& other) const
  {
    return size_ == other.size_ && std::equal(data_, data_ + size_, other.data_);
  }

private:
  const Byte* data_;
  size_t size_;
};

/**
 * @brief Print the content of the buffer to the stream.
 */
std::ostream& operator<<(std::ostream& os, const ConstBuffer& buf);

} // namespace craft

#endif // CRAFT_INCLUDE_CRAFT_CONST_BUFFER_HPP
