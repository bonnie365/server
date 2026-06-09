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

#include "craft/seqmap.hpp"

#include "disable_warnings.hpp"

#include <algorithm>
#include <boost/test/unit_test.hpp>
#include <iostream>
#include <numeric>
#include <random>

BOOST_AUTO_TEST_CASE(seqmap_test_insert)
{
  craft::Seqmap<int, int> seqmap;

  // Sequential inserts
  auto ret(seqmap.insert(std::make_pair(1, 1)));
  BOOST_REQUIRE(ret.first == seqmap.begin());
  BOOST_REQUIRE(ret.second == true);
  seqmap.insert(std::make_pair(2, 2));
  seqmap.insert(std::make_pair(3, 3));

  BOOST_REQUIRE(seqmap.find(1) != seqmap.end() && seqmap.find(1)->second == 1);
  BOOST_REQUIRE(seqmap.find(2) != seqmap.end() && seqmap.find(2)->second == 2);
  BOOST_REQUIRE(seqmap.find(3) != seqmap.end() && seqmap.find(3)->second == 3);

  // Insert head
  seqmap.insert(std::make_pair(0, 0));
  BOOST_REQUIRE(seqmap.find(0) != seqmap.end() && seqmap.find(0)->second == 0);

  // Attempting to insert a duplicate should fail
  ret = seqmap.insert(std::make_pair(2, 2));
  BOOST_REQUIRE(ret.second == false);

  // Insert in between of the sequence should succeed
  seqmap.insert(std::make_pair(5, 5));
  seqmap.insert(std::make_pair(4, 4));

  BOOST_REQUIRE(seqmap.find(4) != seqmap.end() && seqmap.find(4)->second == 4);
  BOOST_REQUIRE(seqmap.find(5) != seqmap.end() && seqmap.find(5)->second == 5);

  int cnt(0);
  for (auto i(seqmap.begin()); i != seqmap.end(); ++i) {
    BOOST_REQUIRE(i->first == i->second);
    BOOST_REQUIRE(i->second == cnt);
    ++cnt;
  }
}

BOOST_AUTO_TEST_CASE(seqmap_test_erase)
{
  craft::Seqmap<int, int> seqmap;
  seqmap.insert(std::make_pair(1, 1));
  seqmap.insert(std::make_pair(2, 2));
  seqmap.insert(std::make_pair(3, 3));
  seqmap.insert(std::make_pair(4, 4));

  BOOST_REQUIRE(seqmap.size() == 4);

  seqmap.pop_front();
  BOOST_REQUIRE(seqmap.size() == 3);
  BOOST_REQUIRE(seqmap.find(1) == seqmap.end());
}

BOOST_AUTO_TEST_CASE(seqmap_test_insert_erase)
{
  std::vector<size_t> vec(1024);
  std::iota(std::begin(vec), std::end(vec), 0);
  std::random_device rd;
  std::mt19937 gen{rd()};
  std::shuffle(std::begin(vec), std::end(vec), gen);

  craft::Seqmap<size_t, size_t> seqmap;
  for (auto i : vec) {
    seqmap.insert(std::make_pair(i, i));
  }
  size_t cnt(0);
  for (auto i : seqmap) {
    BOOST_REQUIRE(i.first == cnt && i.second == cnt);
    ++cnt;
  }

  for (cnt = 0; cnt < vec.size(); ++cnt) {
    BOOST_REQUIRE(seqmap.size() == vec.size() - cnt);
    BOOST_REQUIRE(seqmap.begin()->first == cnt);
    seqmap.pop_front();
  }
}
