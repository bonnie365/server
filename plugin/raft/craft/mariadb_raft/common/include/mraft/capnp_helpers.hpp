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

#ifndef MRAFT_CAPNP_HELPERS_HPP
#define MRAFT_CAPNP_HELPERS_HPP

#include "craft/buffer.hpp"
#include "craft/capnp_helpers.hpp"
#include <kj/io.h>

namespace mraft {
/*
* All the MariaDB Raft Capnp messages will be encapsulated in Craft
* protocol messages or events, so they will be packed along with
* Craft messages. Therefore it suffices to use flat readers and
* builders for MariaDB Raft messages.
*/
using MessageReader = craft::FlatMessageReader;
using MessageBuilder = craft::FlatMessageBuilder;

template <class Capnp, class Func>
void handle_helper(const craft::ConstBuffer& buf, const Func& handle_func)
{
  auto reader = MessageReader{buf};
  handle_func(reader.message().getRoot<Capnp>());
}

template <class Capnp,  class Ret, class Func>
Ret read_helper(const craft::ConstBuffer& buf, const Func& read_func)
{
  auto reader = MessageReader{buf};
  return craft::read_helper<Capnp, Ret, Func>(read_func, reader);
}

template <class Capnp, class Func>
void write_helper(craft::BufferedOutputStream& os, const Func& write_func)
{
  auto builder = MessageBuilder{};
  craft::write_helper<Capnp, Func>(os, write_func, builder);
}

/**
   Helper class to write Capnp messages in craft::buffer.
 */
class BufferedOutputStream : public kj::OutputStream
{
public:
  BufferedOutputStream(craft::Buffer &buf) : m_buf(buf) {}
  BufferedOutputStream(const BufferedOutputStream &)= delete;
  BufferedOutputStream &operator=(const BufferedOutputStream &)= delete;

  void write(const void *buffer, size_t size) override
  {
    m_buf.append(static_cast<const craft::Byte *>(buffer), size);
  }

  // Bring other implementations of write() into the scope.
  using kj::OutputStream::write;

private:
  craft::Buffer &m_buf;
};

} // namespace mraft

#endif /* MRAFT_CAPNP_HELPERS_HPP */
