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

#include "craft/id.hpp"

#include "craft/exception.hpp"

#include "disable_warnings.hpp"

#include <boost/test/unit_test.hpp>

#include <array>
#include <cstdint>

//
// Test identifier construction
//
BOOST_AUTO_TEST_CASE(id_test_construction)
{
  const std::string uuid("65713d7f-adb4-4687-a87f-6b28cf173405");
  craft::Id from_uuid(uuid);

  BOOST_REQUIRE(from_uuid.data_size() == 16);
  BOOST_REQUIRE(from_uuid.to_string() == uuid);
}

// Short-string ids containing '-' or '_' must round-trip verbatim
// rather than falling back to UUID hex form. The dispatch is safe
// because the UUID variant byte (0x80-0xBF) is always outside the
// printable-id character set.
BOOST_AUTO_TEST_CASE(id_test_dash_underscore_roundtrip)
{
  BOOST_REQUIRE_EQUAL(craft::Id("east_us").to_string(), "east_us");
  BOOST_REQUIRE_EQUAL(craft::Id("dc-us-east").to_string(), "dc-us-east");
  BOOST_REQUIRE_EQUAL(craft::Id("a_b-c-d_e").to_string(), "a_b-c-d_e");
  // Pure alphanumeric still works (regression check).
  BOOST_REQUIRE_EQUAL(craft::Id("server1").to_string(), "server1");
}

// The (ptr, size) constructor must reject any size above Id::max_size.
// Previously the upper bound was an assert, so release builds would
// silently memcpy past the storage union when fed untrusted-input
// sizes (e.g. an oversized capnp Data field). Bound enforcement must
// hold at the boundary value exactly.
BOOST_AUTO_TEST_CASE(id_test_construction_rejects_oversized_buffer)
{
  std::array<std::uint8_t, craft::Id::max_size + 1> too_big{};
  too_big.fill(0xAA);
  BOOST_CHECK_THROW(craft::Id(too_big.data(), too_big.size()),
                    craft::InvalidArgument);

  // Boundary: max_size bytes must succeed and populate the full Id.
  std::array<std::uint8_t, craft::Id::max_size> exact{};
  exact.fill(0xAA);
  craft::Id id(exact.data(), exact.size());
  BOOST_REQUIRE_EQUAL(id.data_size(), craft::Id::max_size);

  // Zero-length must also be accepted and produce a nil Id.
  BOOST_CHECK_NO_THROW(craft::Id(exact.data(), 0));
  BOOST_REQUIRE(craft::Id(exact.data(), 0).is_nil());
}
