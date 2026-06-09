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

#include "craft/exception.hpp"
#include "craft/rest.hpp"

#include <boost/algorithm/string/classification.hpp>
#include <boost/algorithm/string/split.hpp>

#include <sstream>

static std::vector<std::string> split_and_remove_empty(
  const std::string& str, const char* separator)
{
  std::vector<std::string> ret;
  boost::algorithm::split(
    ret, str, boost::is_any_of(separator), boost::algorithm::token_compress_on);
  ret.erase(std::remove_if(
              ret.begin(), ret.end(), [](const auto& i) { return i.empty(); }),
    ret.end());
  return ret;
}

static void throw_invalid_value_error(const std::string& uri_str)
{
  std::ostringstream oss;
  oss << "Invalid uri: " << uri_str;
  throw craft::InvalidArgument(oss.str());
}

struct craft::rest::uri::impl {
  std::string path{};
  std::string query{};
  impl(const std::string& uri_str)
    : path {}
    , query {}
  {
    auto components = split_and_remove_empty(uri_str, "?");
    if (components.size() < 1) {
      throw_invalid_value_error(uri_str);
    }
    path = components[0];
    if (components.size() < 2) {
      return;
    }
    if (components.size() == 2) {
      query = components[1];
      return;
    }
    throw_invalid_value_error(uri_str);
  }
};

craft::rest::uri::uri(const std::string& uri_str)
  : impl_ { std::make_unique<impl>(uri_str) }
{
}

craft::rest::uri::~uri() { }

std::string craft::rest::uri::path() const
{
  return impl_->path;
}

std::string craft::rest::uri::query() const
{
  return impl_->query;
}

static std::vector<std::string> split_param(const std::string& param)
{
  auto sep = param.find("=");
  if (sep == std::string::npos) {
    return std::vector<std::string> { { param } };
  } else {
    return std::vector<std::string> { { param.substr(0, sep) },
      { param.substr(sep + 1) } };
  }
}

std::vector<craft::rest::parameter> craft::rest::parse_query(
  const std::string& query)
{
  auto query_vec = split_and_remove_empty(query, "&");
  std::vector<craft::rest::parameter> query_params;
  std::for_each(
    query_vec.cbegin(), query_vec.cend(), [&query_params](const auto& str) {
      auto key_val = split_param(str);
      if (key_val.empty()) {
        return;
      }
      auto key = key_val[0];
      std::string val;
      if (key_val.size() > 1) {
        val = key_val[1];
      }
      query_params.push_back(parameter { key, val });
    });
  return query_params;
}
