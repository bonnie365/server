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

/** @file rest.hpp
 *
 * Helper methods to parse REST queries.
 */

#ifndef CRAFT_REST_HPP
#define CRAFT_REST_HPP

#include <memory>
#include <string>
#include <vector>

namespace craft {
namespace rest {
  /**
   * Uniform resource identifier.
   */
  class uri {
  public:
    uri(const std::string& uri);
    ~uri();
    /**
     * Return uri path
     */
    std::string path() const;
    /**
     * Return uri query part.
     */
    std::string query() const;

  private:
    struct impl;
    std::unique_ptr<impl> impl_;
  };

  /**
   * Query parameter.
   */
  struct parameter {
    std::string key {};
    std::string value {};
  };

  /*
   * Parse query string. Return vector of query parameters.
   */
  std::vector<parameter> parse_query(const std::string& query);
} // namespace rest
} // namespace craft

#endif // CRAFT_REST_HPP
