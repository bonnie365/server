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

#include "craft/rest.hpp"

BOOST_AUTO_TEST_CASE(rest_parse_query_base64)
{
  const std::string query = "params=MgA=";
  auto kv = craft::rest::parse_query(query);
  BOOST_REQUIRE(kv[0].key == "params");
  BOOST_REQUIRE(kv[0].value == "MgA=");
}

BOOST_AUTO_TEST_CASE(rest_parse_uri)
{
  craft::rest::uri uri { "/0/rest/repl/sst?params=MgA=" };
  BOOST_REQUIRE(uri.path() == "/0/rest/repl/sst");
  BOOST_REQUIRE(uri.query() == "params=MgA=");
}
