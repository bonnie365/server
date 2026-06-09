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

#include "craft/leader_tracker_rpc.hpp"

#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(leader_request_call_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 1 };
  craft::LeaderRequestCall call { id, rpc_id };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  call.write_capnp(builder);
  auto reader = builder.asReader();
  craft::LeaderRequestCall read_call;
  read_call.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(call.id(), read_call.id());
  BOOST_REQUIRE_EQUAL(call.rpc_id(), read_call.rpc_id());
}

BOOST_AUTO_TEST_CASE(leader_request_result_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 1 };
  craft::Address address { "127.0.0.1", 1 };
  craft::Id leader_id { "leader" };
  craft::Term term { 1 };
  craft::LeaderInfo leader_info { leader_id, address, term };

  craft::LeaderRequestResult result { id, rpc_id, leader_info };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  result.write_capnp(builder);
  auto reader = builder.asReader();
  craft::LeaderRequestResult read_result;
  read_result.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(result.id(), read_result.id());
  BOOST_REQUIRE_EQUAL(result.rpc_id(), read_result.rpc_id());
  BOOST_REQUIRE_EQUAL(result.current_leader(), read_result.current_leader());
}
