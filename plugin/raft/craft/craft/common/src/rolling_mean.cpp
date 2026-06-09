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

#include "craft/rolling_mean.hpp"

#include <boost/circular_buffer.hpp>

#include <numeric>

struct craft::RollingMean::impl {
  boost::circular_buffer<long long> values;
  impl(size_t window_size)
    : values(window_size)
  {
  }
};

craft::RollingMean::RollingMean(size_t window_size)
  : impl_(std::make_unique<impl>(window_size))
{
}

craft::RollingMean::~RollingMean() { }

void craft::RollingMean::acc(long long val)
{
  impl_->values.push_back(val);
}

double craft::RollingMean::mean() const
{
  if (impl_->values.empty())
    return 0.;

  return std::accumulate(impl_->values.begin(), impl_->values.end(), 0.0)
    / static_cast<double>(impl_->values.size());
}

long long craft::RollingMean::max() const
{
  auto it = std::max_element(impl_->values.begin(), impl_->values.end());
  if (it == impl_->values.end()) {
    return 0;
  }
  return *it;
}
