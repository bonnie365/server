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

#include "craft/client_info.hpp"

#include <capnp/message.h>

BOOST_AUTO_TEST_CASE(client_info_capnp)
{
  const craft::Id client_id { "client" };
  const craft::IncarnationId incarnation { 1 };
  const craft::StateId state_id { "10000000-0000-0000-0000-000000000000" };
  const craft::Index session_token { 11 };
  const craft::Clock::Duration timeout { craft::Clock::Seconds(15) };

  craft::ClientInfo info { client_id, incarnation, state_id, session_token,
    timeout, craft::Buffer{}, craft::ClientInfo::Capabilities::result_reconstruction};

  ::capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::ClientInfo>();
  info.write_capnp(builder);

  auto reader = builder.asReader();
  craft::ClientInfo read_info;
  read_info.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(info, read_info);
}
