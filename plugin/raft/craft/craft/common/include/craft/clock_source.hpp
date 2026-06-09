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

/** @file clock_source.hpp Clock source interface. */
#ifndef CRAFT_CLOCK_SOURCE_HPP
#define CRAFT_CLOCK_SOURCE_HPP

#include "craft/clock.hpp"

namespace craft {

/** @class ClockSource Clock source interface.
 *
 * ClockSource provides an interface for accessing current time.
 * The implementations must provide monotonic clock source.
 *
 * The default clock source is system monotonic clock source.
 */
class ClockSource {
public:
  ClockSource() = default;
  ClockSource(const ClockSource&) = delete;
  ClockSource& operator=(ClockSource&) = delete;

  virtual ~ClockSource() = default;

  /** Return current time. */
  virtual Clock::time_point cur_time() const = 0;

  /** Return global clock source. */
  static const ClockSource& get();

  /** Convenience method to get now from current clock source. */
  static Clock::time_point now() {
    return get().cur_time();
  }

  /** Set global clock source. If @p clock is nullptr, the default
   * clock source is assigned as global clock source. */
  static void set(const ClockSource* clock);
};

} // namespace craft

#endif /* CRAFT_CLOCK_SOURCE_HPP */
