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

#include "craft/types.hpp"

#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(monotonic_integer_construct_default)
{
  craft::MonotonicInteger<long> value;
  BOOST_REQUIRE(value.get() == 0);
}

BOOST_AUTO_TEST_CASE(monotonic_integer_construct_value)
{
  craft::MonotonicInteger<long> value { 1 };
  BOOST_REQUIRE(value.get() == 1);
}

BOOST_AUTO_TEST_CASE(monotonic_integer_less)
{
  craft::MonotonicInteger<long> left { 1 };
  craft::MonotonicInteger<long> right { 2 };
  BOOST_REQUIRE(left < right);
}

BOOST_AUTO_TEST_CASE(monotonic_integer_less_or_equal)
{
  craft::MonotonicInteger<long> left { 1 };
  craft::MonotonicInteger<long> right { 2 };
  BOOST_REQUIRE(left <= right);
  right = 1;
  BOOST_REQUIRE(left <= right);
}

BOOST_AUTO_TEST_CASE(monotonic_integer_greater)
{
  craft::MonotonicInteger<long> left { 2 };
  craft::MonotonicInteger<long> right { 1 };
  BOOST_REQUIRE(left > right);
}

BOOST_AUTO_TEST_CASE(monotonic_integer_greater_or_equal)
{
  craft::MonotonicInteger<long> left { 2 };
  craft::MonotonicInteger<long> right { 1 };
  BOOST_REQUIRE(left >= right);
  right = 2;
  BOOST_REQUIRE(left >= right);
}

BOOST_AUTO_TEST_CASE(monotonic_integer_equal)
{
  craft::MonotonicInteger<long> left { 1 };
  craft::MonotonicInteger<long> right { 1 };
  BOOST_REQUIRE(left == right);
}

BOOST_AUTO_TEST_CASE(monotonic_integer_not_equal)
{
  craft::MonotonicInteger<long> left { 1 };
  craft::MonotonicInteger<long> right { 2 };
  BOOST_REQUIRE(left != right);
}

BOOST_AUTO_TEST_CASE(monotonic_integer_std_min)
{
  craft::MonotonicInteger<long> left { 1 };
  craft::MonotonicInteger<long> right { 2 };
  BOOST_REQUIRE(std::min(left, right) == 1);
}
