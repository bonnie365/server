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

#include "craft/cluster_io_stream.hpp"

#include <ostream>

namespace craft
{

std::ostream &operator<<(std::ostream &os, ClusterIoStream::Status status)
{
    switch (status)
    {
    case ClusterIoStream::Status::success:
        os << "success";
        break;
    case ClusterIoStream::Status::want_read:
        os << "want_read";
        break;
    case ClusterIoStream::Status::want_write:
        os << "want_write";
        break;
    case ClusterIoStream::Status::eof:
        os << "eof";
        break;
    case ClusterIoStream::Status::error:
        os << "error";
        break;
    }
    return os;
}

} /* namespace craft */

