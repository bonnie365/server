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

#ifndef CRAFT_CONST_BUFFER_SEQUENCE_HPP
#define CRAFT_CONST_BUFFER_SEQUENCE_HPP

#include "const_buffer.hpp"

#include <boost/container/small_vector.hpp>

#include <numeric>
#include <vector>

namespace craft {
/** Helper class to contain sequence of ConstBuffers
 * and maintain the number of bytes consumed from the buffer
 * sequence. The user must ensure that the buffers referred by
 * ConstBuffers remain valid for the lifetime of the
 * container.
 */

class ConstBufferSequence {

public:
  /** Append a shared_ptr to ConstBuffer  */
  void append(const ConstBuffer& buf)
  {
    buffers_.push_back(buf);
  }
  /** Consume num_bytes from the buffer sequence. */
  void consume(size_t num_bytes)
  {
    bytes_consumed_ += num_bytes;
  }

  /** Iterate over buffers and call fn for each buffer. Terminate
   * iteration if fn returns false. */
  void for_each(const std::function<bool(const ConstBuffer&)>& fn) const noexcept
  {
    size_t off = bytes_consumed_;
    for (const auto& buf : buffers_) {
      if (off >= buf.size()) {
        off -= buf.size();
        continue;
      }
      if (!fn({buf.data() + off, buf.size() - off})) {
        break;
      }
      off = 0;
    }
  }

  /** Return vector of ConstBuffers representing unconsumed data. */
  std::vector<ConstBuffer> buffers() const
  {
    std::vector<ConstBuffer> ret;
    for_each([&ret](const auto& buf) {
      ret.push_back(buf);
      return true;
    });
    return ret;
  }

  /** Return total size of all buffers, minus consumed bytes. */
  size_t size() const
  {
    size_t tot = std::accumulate(buffers_.begin(), buffers_.end(), size_t(0),
      [](size_t acc, const auto& buf) {
        return acc + buf.size();
      });
    assert(tot >= bytes_consumed_);
    return tot - bytes_consumed_;
  }

  size_t bytes_consumed() const {
    return bytes_consumed_;
  }

  /** Reset the buffer in default constructed state */
  void reset() {
    buffers_.clear();
    bytes_consumed_ = 0;
  }
private:
  /* Most of the protocol messages consist of header and body,
   * preallocate space for both. */
  boost::container::small_vector<ConstBuffer, 2> buffers_ {};
  size_t bytes_consumed_ { 0 };
};
} /* namespace craft */

#endif /* CRAFT_CONST_BUFFER_SEQUECEN_HPP */