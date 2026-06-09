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

//
// Multiple readers/single writer type of locking.
//
// For usage refer to boost documentation.
//

#pragma once
#ifndef CRAFT_SHARED_LOCK_HPP
#define CRAFT_SHARED_LOCK_HPP

#include <boost/thread/locks.hpp>
#include <boost/thread/shared_mutex.hpp>

namespace craft {
// Shared mutex
using shared_mutex = boost::shared_mutex;
// Shared lock
template <class M> using shared_lock = boost::shared_lock<M>;
// Unique lock
template <class M> using unique_lock = boost::unique_lock<M>;

// Lock option tags
using adopt_lock_t = boost::adopt_lock_t;
using defer_lock_t = boost::defer_lock_t;
using try_to_lock_t = boost::try_to_lock_t;

constexpr adopt_lock_t adopt_lock {};
constexpr defer_lock_t defer_lock {};
constexpr try_to_lock_t try_to_lock {};
} // namespace craft

#endif // CRAFT_SHARED_LOCK_HPP
