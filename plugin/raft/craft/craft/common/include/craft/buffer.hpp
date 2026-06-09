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

/** @file buffer.hpp
 *
 * A wrapper to vector like container of bytes, allowing only appending of data.
 */

#ifndef CRAFT_BUFFER_HPP
#define CRAFT_BUFFER_HPP

#include "buffered_output_stream.hpp"
#include "byte.hpp"
#include "pool_alloc.hpp"

#include <boost/container/small_vector.hpp>

#include <atomic> // std::atomic
#include <memory> // std::shared_ptr

namespace craft {
class ConstBuffer;
class Buffer {
public:
  Buffer()
    : buf_()
  {
    ++global_count_;
  }
  template <class I>
  Buffer(I begin, I end)
    : buf_(begin, end)
  {
    ++global_count_;
  }

  Buffer(const Buffer& other)
    : buf_(other.buf_)
  {
    ++global_count_;
  }

  Buffer(Buffer&& other) noexcept
    : buf_(std::move(other.buf_))
  {
    ++global_count_;
  }

  Buffer(const ConstBuffer&);

  ~Buffer()
  {
    --global_count_;
    assert(global_count_.load() >= 0);
  }

  Buffer& operator=(Buffer other)
  {
    std::swap(buf_, other.buf_);
    return *this;
  }

  void append(Byte b) { buf_.push_back(b); }
  void append(const Byte* begin, size_t size)
  {
    buf_.insert(buf_.end(), begin, begin + size);
  }
  Byte* data() { return buf_.data(); }
  const Byte* data() const { return buf_.data(); }
  Byte& operator[](size_t pos) { return buf_[pos]; }
  const Byte& operator[](size_t pos) const { return buf_[pos]; }
  size_t capacity() const { return buf_.capacity(); }
  size_t size() const { return buf_.size(); }
  size_t empty() const { return buf_.empty(); }
  void reserve(size_t size) { buf_.reserve(size); }
  void resize(size_t size) { buf_.resize(size); }
  void clear() { return buf_.clear(); }
  void shrink_to_fit() { buf_.shrink_to_fit(); }

  bool operator==(const Buffer& other) const { return buf_ == other.buf_; }
  static long long global_count() { return global_count_; }

private:
  boost::container::small_vector<Byte, 128> buf_;

  static std::atomic_llong global_count_;
};

class BufferOutputStream : public BufferedOutputStream {
public:
  BufferOutputStream(Buffer& buf)
    : buf_ { buf }
  {
  }

private:
  void append(const Byte* buffer, size_t size) override
  {
    buf_.append(buffer, size);
  }
  Buffer& buf_;
};

template <typename... Args> std::shared_ptr<Buffer> make_buffer(Args&&... args)
{
  return craft::pool_alloc<Buffer>::allocate_shared(args...);
}
} // namespace craft

#endif // CRAFT_BUFFER_HPP
