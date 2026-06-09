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

#include "mraft/grastate.hpp"

#include "craft/fake_store.hpp" // Fake store

#include <boost/test/unit_test.hpp>

struct Grastate_fixture
{
  craft::fake_store store;
  mraft::Grastate gra{store};
};

BOOST_FIXTURE_TEST_CASE(grastate_construct, Grastate_fixture)
{
  // Test case in the fixture
}

BOOST_FIXTURE_TEST_CASE(grastate_read_node_id, Grastate_fixture)
{
  BOOST_REQUIRE_EQUAL(gra.read_node_id(), craft::Id{});
  std::string id_str{"node_id: id"};
  store.write(craft::Buffer{id_str.data(), id_str.data() +id_str.size()});
  // Force re-reading the state after direct changes to the store.
  mraft::Grastate read_gra{store};
  BOOST_REQUIRE_EQUAL(read_gra.read_node_id(), craft::Id{"id"});
}

BOOST_FIXTURE_TEST_CASE(grastate_write_node_id, Grastate_fixture)
{
  gra.write({"id"}, gra.read_cluster_id(), gra.read_safe_to_bootstrap(), 0, true);
  BOOST_REQUIRE_EQUAL(gra.exists(), true);
  BOOST_REQUIRE_EQUAL(gra.read_node_id(), craft::Id{"id"});
  auto store_buf = store.buffer();
  std::string store_str{store_buf.data(),
                        store_buf.data() + store_buf.size()};
  BOOST_REQUIRE_EQUAL(store_str, "cluster_id: \nnode_id: id\nsafe_to_bootstrap: 0\nlast_event_index: 0\nsafe_to_recover: 1\n");
}

BOOST_FIXTURE_TEST_CASE(grastate_exists, Grastate_fixture)
{
  BOOST_REQUIRE_EQUAL(gra.exists(), false);
}
