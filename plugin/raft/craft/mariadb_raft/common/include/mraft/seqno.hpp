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
#ifndef MRAFT_SEQNO_HPP
#define MRAFT_SEQNO_HPP

#include "craft/monotonic_integer.hpp"

namespace mraft {
// MariaDB Raft sequence number type for ordering events
// Value 0 denotes null/empty/initial value
using Seqno = craft::MonotonicInteger<long long>;
} // namespace mraft

#endif // MRAFT_SEQNO_HPP
