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

#include "craft/client_rpc.hpp"
#include "rpc_dispatch.hpp"

#include <boost/test/unit_test.hpp>

struct RpcDispatchFixture
{
  craft::IoTracker io_tracker;
  craft::RpcDispatch rd{io_tracker};
};

BOOST_FIXTURE_TEST_CASE(test_rpc_dispatch_register_handler, RpcDispatchFixture)
{
  craft::Id id { "1" };
  craft::Rpc::type_id type_id { craft::Rpc::client_request_call };
  auto fn = [](const std::shared_ptr<const craft::Rpc>&) {};
  rd.register_handler(id, type_id, fn);
}

BOOST_FIXTURE_TEST_CASE(test_rpc_dispatch_deregister_handler, RpcDispatchFixture)
{
  craft::Id id { "1" };
  craft::Rpc::type_id type_id { craft::Rpc::client_request_call };
  auto fn = [](const std::shared_ptr<const craft::Rpc>&) {};
  rd.register_handler(id, type_id, fn);
  rd.deregister_handler(id, type_id);
}

static std::shared_ptr<const craft::Rpc> make_crc(const craft::Id& source_id)
{
  static std::string dummy { "str" };
  static craft::StateId state_id { "10000000-0000-0000-0000-000000000000" };
  return std::make_shared<const craft::ClientRequestCall>(source_id, state_id,
    craft::RpcId { source_id, 1 }, craft::IncarnationId { 1 }, craft::Id {}, 0,
    craft::ConstBuffer(dummy.data(), dummy.size()), craft::Index {});
}

BOOST_FIXTURE_TEST_CASE(test_rpc_dispatch_dispatch_one, RpcDispatchFixture)
{
  craft::Id source_id { "source" };
  craft::Id target_id { "target" };

  craft::Rpc::type_id type_id { craft::Rpc::client_request_call };
  size_t count { 0 };
  auto fn = [&count](const std::shared_ptr<const craft::Rpc>&) { ++count; };
  rd.register_handler(target_id, type_id, fn);
  rd.deliver(target_id, make_crc(source_id));
  BOOST_REQUIRE(count == 1);
}

static std::shared_ptr<const craft::Rpc> make_cfc(const craft::Id& source_id)
{
  static craft::StateId state_id { "10000000-0000-0000-0000-000000000000" };
  return std::make_shared<const craft::ClientFeedbackCall>(source_id,
    craft::IncarnationId { 1 }, state_id, craft::Index { 10 });
}

BOOST_FIXTURE_TEST_CASE(test_rpc_dispatch_client_feedback, RpcDispatchFixture)
{
  craft::Id source_id { "source" };
  craft::Id target_id { "target" };

  craft::Rpc::type_id type_id { craft::Rpc::client_feedback_call };
  size_t count { 0 };
  auto fn = [&count](const std::shared_ptr<const craft::Rpc>&) { ++count; };
  rd.register_handler(target_id, type_id, fn);
  rd.deliver(target_id, make_cfc(source_id));
  BOOST_REQUIRE(count == 1);
}
