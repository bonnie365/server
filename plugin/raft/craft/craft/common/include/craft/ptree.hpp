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

/** @file ptree.hpp
 *
 * Alias types and convenience functions around Boost property tree.
 */

#ifndef CRAFT_INCLUDE_CRAFT_PTREE_HPP
#define CRAFT_INCLUDE_CRAFT_PTREE_HPP

#include <boost/property_tree/ptree.hpp>
#include <iosfwd>

namespace craft {
using Ptree = boost::property_tree::ptree;

/* Read ini into ptree.
 *
 * @param is Input stream.
 * @param ptree Ptree to read into.
 */
void read_ini(std::istream& is, Ptree& ptree);

/* Write ptree into ini.
 *
 * @param os Output stream.
 * @param ptree Ptree to write out.
 */
void write_ini(std::ostream&, const Ptree& ptree);

/* Read json into ptree.
 *
 * @param is Input stream.
 * @param ptree Ptree to read into.
 */
void read_json(std::istream&, Ptree& ptree);

/* Read json from file into ptree.
 *
 * @param file Name of the file to read from.
 * @param ptree Ptree to read into.
 */
void read_json(const std::string& file, Ptree& ptree);

/*
 * Write ptree into json.
 *
 * Note that the whitespace stripping algorithm is very rudimentary.
 * It strips all whitespace characters outside double quoted strings
 * and nothing inside. It also does not take escaping into account.
 *
 * @param os Output stream.
 * @param ptree Ptree to write out.
 * @param strip_whitespace Set to true to strip whitespace outside elements.
 */
void write_json(std::ostream& os, const Ptree& ptree, bool strip_whitespace);
}

#endif /* CRAFT_INCLUDE_CRAFT_PTREE_HPP */
