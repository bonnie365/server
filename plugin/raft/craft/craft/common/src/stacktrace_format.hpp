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

/** @file stacktrace_format.hpp
 * Override for boost default stacktrace formatting. */

#ifndef CRAFT_STACKTRACE_FORMAT_HPP
#define CRAFT_STACKTRACE_FORMAT_HPP

#include <boost/stacktrace/stacktrace_fwd.hpp>

#include <algorithm>
#include <ios>
#include <iosfwd>
#include <string>

namespace craft {

/** Remove excessive cruft from function names. */
static inline std::string strip_name(const std::string& name)
{
  return name.substr(0, name.find_first_of("(<")) + "()";
}

/** Shorten paths to contain only last few directories for context. */
static inline std::string strip_path(const std::string& path)
{
  auto pos = path.rfind("/");
  int cnt = 0;
  while (pos != std::string::npos && cnt++ < 2) {
    pos = path.rfind("/", pos - 1);
  }
  return (
    pos == std::string::npos ? path : path.substr(pos, std::string::npos));
}

template <class CharT, class TraitsT, class Allocator>
std::basic_ostream<CharT, TraitsT>& do_stream_st(
  std::basic_ostream<CharT, TraitsT>& os,
  const boost::stacktrace::basic_stacktrace<Allocator>& bt)
{
  const std::streamsize w = os.width();
  const std::size_t frames = bt.size();
  for (std::size_t i = 0; i < frames; ++i) {
    os.width(2);
    os << i;
    os.width(w);
    os << "# ";
    os << strip_name(bt[i].name());
    os << " ";
    os << strip_path(bt[i].source_file());
    os << ":";
    os << bt[i].source_line();
    os << '\n';
  }
  return os;
}
} // namespace craft

namespace boost {
namespace stacktrace {

  template <class CharT, class TraitsT, class Allocator>
  std::basic_ostream<CharT, TraitsT>& do_stream_st(
    std::basic_ostream<CharT, TraitsT>& os,
    const basic_stacktrace<Allocator>& bt);

  template <class CharT, class TraitsT>
  std::basic_ostream<CharT, TraitsT>& operator<<(
    std::basic_ostream<CharT, TraitsT>& os, const stacktrace& bt)
  {
    return craft::do_stream_st(os, bt);
  }

} // namespace stacktrace
} // namespace boost

#endif /* CRAFT_STACKTRACE_FORMAT_HPP */
