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

/** @file rolling_mean.hpp
 *
 * Helper class to compute rolling means.
 *
 * Currently works only for long long data type.
 */

#ifndef CRAFT_ROLLING_MEAN_HPP
#define CRAFT_ROLLING_MEAN_HPP

#include <memory> // std::unique_ptr<>

namespace craft {
class RollingMean {
public:
  /**
   * Construct a new RollingMean.
   *
   * @param window_size Window size of the rolling mean.
   */
  RollingMean(size_t window_size);
  /**
   * Destructor.
   */
  ~RollingMean();
  /**
   * Accumulate one sample.
   */
  void acc(long long val);
  /**
   * Compute rolling mean over accumulated values.
   */
  double mean() const;

  /**
   * Return max value within the window.
   */
  long long max() const;
private:
  struct impl;
  std::unique_ptr<impl> impl_;
};
} // namespace craft

#endif // CRAFT_ROLLING_MEAN_HPP
