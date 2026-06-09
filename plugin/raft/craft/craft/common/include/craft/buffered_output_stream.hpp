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

#ifndef CRAFT_BUFFERED_OUTPUT_STREAM_HPP
#define CRAFT_BUFFERED_OUTPUT_STREAM_HPP

#include "craft/byte.hpp"

#include <kj/io.h>

namespace craft {
/**
 * Helper class to serialize Capnp messages into
 * buffer. The buffer interface must implement
 * append() method.
 */
class BufferedOutputStream : public kj::OutputStream {
public:
  BufferedOutputStream() { }
  BufferedOutputStream(const BufferedOutputStream&) = delete;
  BufferedOutputStream& operator=(const BufferedOutputStream&) = delete;

private:
  virtual void append(const Byte* buffer, size_t size) = 0;
  void write(const void* buffer, size_t size) override
  {
    append(static_cast<const Byte*>(buffer), size);
  }
  // Bring other implementations of write into the scope.
  using kj::OutputStream::write;
};
} // namespace craft

#endif // CRAFT_BUFFERED_OUTPUT_STREAM_HPP
