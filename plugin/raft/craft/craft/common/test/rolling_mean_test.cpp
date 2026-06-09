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

#include <boost/test/unit_test.hpp>

#include "craft/rolling_mean.hpp"

BOOST_AUTO_TEST_CASE(rolling_mean_test_empty)
{
  craft::RollingMean mean(2);
  BOOST_REQUIRE(mean.mean() == 0.0);
}

BOOST_AUTO_TEST_CASE(
  rolling_mean_test_simple, *boost::unit_test::tolerance(0.00001))
{
  craft::RollingMean mean(2);
  mean.acc(1);
  BOOST_REQUIRE(mean.mean() == 1);
  mean.acc(2);
  BOOST_REQUIRE(mean.mean() == 1.5);
}

BOOST_AUTO_TEST_CASE(
  rolling_mean_test_roll_over, *boost::unit_test::tolerance(0.00001))
{
  craft::RollingMean mean(2);
  mean.acc(1);
  mean.acc(2);
  mean.acc(3);
  BOOST_REQUIRE(mean.mean() == 2.5);
}
