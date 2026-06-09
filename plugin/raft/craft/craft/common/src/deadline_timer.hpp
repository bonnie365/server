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

/** @file deadline_timer.hpp
 *
 *  @brief Deadline timer implementation for Craft.
 *
 * This file contains type definitions for deadline timer based on
 * boost::asio::deadline_timer.
 *
 * @note Do not use types and classes from this file directly. Use
 * deadline_timer_state.hpp instead.
 */

#pragma once
#ifndef CRAFT_ASIO_DEADLINE_TIMER_HPP
#define CRAFT_ASIO_DEADLINE_TIMER_HPP

#include "craft/clock.hpp"
#include "craft/clock_source.hpp"

#include <boost/asio/deadline_timer.hpp>
#include <boost/bind.hpp>

namespace craft {
template <typename C> struct cxx11_traits {
  typedef typename C::time_point time_type;
  typedef typename C::duration duration_type;

  static time_type now() { return ClockSource::now(); }

  static time_type add(time_type t, duration_type d) { return (t + d); }

  static duration_type subtract(time_type t1, time_type t2)
  {
    return (t1 - t2);
  }

  static bool less_than(time_type t1, time_type t2) { return (t1 < t2); }

  static boost::posix_time::time_duration to_posix_duration(duration_type d)
  {
    using std::chrono::duration_cast;
    auto in_sec = duration_cast<std::chrono::seconds>(d);
    auto in_usec = duration_cast<std::chrono::microseconds>(d - in_sec);
    boost::posix_time::time_duration result
      = boost::posix_time::seconds(in_sec.count())
      + boost::posix_time::microseconds(in_usec.count());
    return result;
  }
};

using DeadlineTimer
  = boost::asio::basic_deadline_timer<Clock, cxx11_traits<Clock>>;
} // namespace craft

#endif // CRAFT_ASIO_DEADLINE_TIMER_HPP
