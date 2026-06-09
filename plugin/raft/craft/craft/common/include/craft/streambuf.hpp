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

/**
 * @file streambuf.hpp
 * This file defines a streambuf class which is used in IO operations.
 * The type is currently a type alias from boost::asio::streambuf.
 */
#ifndef CRAFT_STREAMBUF_HPP
#define CRAFT_STREAMBUF_HPP

#include <boost/asio/buffer.hpp>
#include <boost/asio/streambuf.hpp>

namespace craft
{
using Streambuf = boost::asio::streambuf;
using MutableBuffersType = boost::asio::streambuf::mutable_buffers_type;
template <typename Type>
Type buffer_cast(const MutableBuffersType& buf) {
    return static_cast<Type>(buf.data());
}
static inline size_t buffer_size(const MutableBuffersType& buf) {
    return boost::asio::buffer_size(buf);
}
} /* namespace craft */

#endif /* CRAFT_STREAMBUF_HPP */