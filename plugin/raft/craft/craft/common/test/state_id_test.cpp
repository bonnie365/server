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

#include "craft/state_id.hpp"
#include "craft/exception.hpp"
#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(state_id_default)
{
  craft::StateId state_id;
  BOOST_REQUIRE_EQUAL(
    state_id.to_string(), "00000000-0000-0000-0000-000000000000");
}

BOOST_AUTO_TEST_CASE(state_id_from_string)
{
  craft::StateId state_id("12345678-90ab-cdef-1234-567890abcdef");
  BOOST_REQUIRE_EQUAL(
    state_id.to_string(), "12345678-90ab-cdef-1234-567890abcdef");
}

BOOST_AUTO_TEST_CASE(state_id_from_invalid_string)
{
  BOOST_REQUIRE_THROW(craft::StateId("invalid"), craft::InvalidArgument);
}
