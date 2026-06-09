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

#include "server_info.cpp"

BOOST_AUTO_TEST_CASE(server_info_capnp)
{
  craft::Buffer buf;
  const craft::StateId state_id { "10000000-0000-0000-0000-000000000000" };
  craft::ServerInfo server_info { craft::Id { "server" }, state_id, 1,
    "follower", { "127.0.0.1", 10001 }, { 17 }, { 18 }, 10 };
  ::capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::ServerInfo>();
  server_info.write_capnp(builder);
  auto reader = builder.asReader();

  craft::ServerInfo read_server_info;
  read_server_info.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(server_info.id(), read_server_info.id());
  BOOST_REQUIRE_EQUAL(server_info.state_id(), read_server_info.state_id());
  BOOST_REQUIRE_EQUAL(server_info.weight(), read_server_info.weight());
  BOOST_REQUIRE_EQUAL(server_info.address(), read_server_info.address());
  BOOST_REQUIRE_EQUAL(server_info.role(), read_server_info.role());
  BOOST_REQUIRE_EQUAL(server_info.position(), read_server_info.position());
  BOOST_REQUIRE_EQUAL(server_info.leadership_priority(),
                      read_server_info.leadership_priority());
}
