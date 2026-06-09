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

/** @file fake_clock_source.hpp Test double for clock source. */
#ifndef CRAFT_FAKE_CLOCK_SOURCE_HPP
#define CRAFT_FAKE_CLOCK_SOURCE_HPP

#include "craft/clock_source.hpp"

#include <cassert>

namespace craft {
/** @class FakeClockSource Clock source test double.
 *
 * The initial time point is zero.
 */
class FakeClockSource : public ClockSource {
public:
  FakeClockSource() : cur_time_{ } { }
  Clock::time_point cur_time() const override { return cur_time_; }
  /** Increment current time by given duration. */
  void inc_time(const craft::Clock::duration& duration) {
    cur_time_ += duration;
  }
  /** Set current time to given time point. */
  void set_time(const craft::Clock::time_point& time) {
    assert(time >= cur_time_);
    cur_time_ = time;
  }
private:
  Clock::time_point cur_time_;
};
} // namespace craft

#endif /* CRAFT_FAKE_CLOCK_SOURCE_HPP */
