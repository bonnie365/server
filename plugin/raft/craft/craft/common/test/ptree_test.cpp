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

#include "craft/ptree.hpp"

BOOST_AUTO_TEST_CASE(ptree_json_strip_whitespace)
{
  craft::Ptree ptree;
  ptree.put("n1", "nowhitespace");
  ptree.put("n2", "yes white space");
  ptree.put("n 3", "yes w");
  std::ostringstream os;
  craft::write_json(os, ptree, true);

  BOOST_REQUIRE_EQUAL(os.str(),
    "{\"n1\":\"nowhitespace\",\"n2\":\"yes white space\",\"n 3\":\"yes w\"}");
}
