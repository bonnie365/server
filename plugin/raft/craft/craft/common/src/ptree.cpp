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

#include "craft/ptree.hpp"

#include <boost/property_tree/ini_parser.hpp>
#include <boost/property_tree/json_parser.hpp>

void craft::read_ini(std::istream& is, Ptree& ptree)
{
  boost::property_tree::read_ini(is, ptree);
}

void craft::write_ini(std::ostream& os, const Ptree& ptree)
{
  boost::property_tree::write_ini(os, ptree);
}

void craft::read_json(std::istream& is, Ptree& ptree)
{
  boost::property_tree::read_json(is, ptree);
}

void craft::read_json(const std::string& file, Ptree& ptree)
{
  std::ifstream is{file};
  read_json(is, ptree);
}

void craft::write_json(
  std::ostream& os, const Ptree& ptree, bool const strip_whitespace)
{
  if (! strip_whitespace)
  {
    boost::property_tree::write_json(os, ptree);
    return;
  }

  std::ostringstream oss;
  boost::property_tree::write_json(oss, ptree);
  auto str = oss.str();
  size_t dqcount = 0;
  auto is_space = [&dqcount](char c) -> bool {
    if (c == '"') {
      ++dqcount;
    }
    /* If dboule quote count is even, the space is outside quotes. */
    if (std::isspace(c) && (dqcount % 2) == 0) {
      return true;
    }
    return false;
  };
  str.erase(std::remove_if(str.begin(), str.end(), is_space), str.end());
  os << str;
}
