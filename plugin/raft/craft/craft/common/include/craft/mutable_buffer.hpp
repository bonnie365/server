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

#ifndef CRAFT_MUTABLE_BUFFER_HPP
#define CRAFT_MUTABLE_BUFFER_HPP

#include "buffer.hpp"

namespace craft {
/** A helper class to represent mutable buffer area.
 * The class interface provides a pointer to the beginning of
 * mutable are and the size of the mutable area, but does not provide
 * any mechanism to alter the underlying buffer size or offset.
 */
class MutableBuffer {
public:
  /** Construct a mutable buffer from Buffer, data starting at given
   * offset.
   */
  MutableBuffer(Buffer& buf, size_t offset)
    : buf_ { buf }
    , offset_ { offset }
  {
    assert(offset_ < buf_.size());
  }

  /** Return pointer at the beginning of mutable data. */
  Byte* data() { return buf_.data() + offset_; }
  /** Return size of the mutable data buffer. */
  size_t size() const { return buf_.size() - offset_; }

private:
  Buffer& buf_;
  size_t offset_;
};
} /* namespace craft */

#endif /* CRAFT_MUTABLE_BUFFER_HPP */