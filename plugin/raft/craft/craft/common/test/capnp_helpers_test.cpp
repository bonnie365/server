/*
 * Copyright (C) 2026 MariaDB plc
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

#include "craft/capnp_helpers.hpp"

#include "craft/exception.hpp"

#include "disable_warnings.hpp"

#include <boost/test/unit_test.hpp>

#include <array>

// An empty capnp Data field deserializes to a nil Id.
BOOST_AUTO_TEST_CASE(capnp_helpers_read_id_empty)
{
  ::capnp::Data::Reader empty {};
  craft::Id id = craft::read_id(empty);
  BOOST_REQUIRE(id.is_nil());
}

// A Data field of size exactly Id::max_size is the largest valid Id.
BOOST_AUTO_TEST_CASE(capnp_helpers_read_id_max_size)
{
  std::array<kj::byte, craft::Id::max_size> bytes {};
  bytes.fill(0xAB);
  ::capnp::Data::Reader reader { bytes.data(), bytes.size() };
  craft::Id id = craft::read_id(reader);
  BOOST_REQUIRE_EQUAL(id.data_size(), craft::Id::max_size);
}

// A Data field larger than Id::max_size must throw rather than
// overflow the Id's fixed-size storage. This is the wire-data attack
// surface for every Id-typed capnp field.
BOOST_AUTO_TEST_CASE(capnp_helpers_read_id_rejects_oversized)
{
  std::array<kj::byte, craft::Id::max_size + 1> too_big {};
  too_big.fill(0xAB);
  ::capnp::Data::Reader reader { too_big.data(), too_big.size() };
  BOOST_CHECK_THROW(craft::read_id(reader), craft::InvalidArgument);
}
