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

#include "craft/id.hpp"

#include "craft/logger.hpp"

#include "craft/exception.hpp"

#include <boost/lexical_cast.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <boost/uuid/random_generator.hpp>

craft::Id::Id(const std::string& s)
  : uuid_()
{
  if (s.size() == 36) {
    // Length matches to legitimate UUID string
    boost::uuids::uuid u(boost::lexical_cast<boost::uuids::uuid>(s));
    assert(u.size() == sizeof(uuid_.b));
    std::copy(u.begin(), u.end(), uuid_.b);
  } else if (s.size() < 16) {
    // Copy string as verbatim to uuid_ buffer
    memset(&uuid_, 0, sizeof(uuid_));
    std::copy(s.begin(), s.end(), uuid_.b);
  } else {
    std::ostringstream oss;
    oss << "id string '" << s << "' is too long, maximum 16";
    throw RuntimeError(oss.str());
  }
}

craft::Id craft::Id::random()
{
  Id ret;

  static_assert(boost::uuids::uuid::static_size() == sizeof(uuid_),
                "Boost uuid static size does not match Id::uuid_ size");
  auto uuid = boost::uuids::random_generator()();
  std::copy(uuid.begin(), uuid.end(), ret.uuid_.b);
  return ret;
}

std::string craft::Id::to_string() const
{
  std::ostringstream os;
  os << *this;
  return os.str();
}

std::ostream& craft::Id::write(std::ostream& os) const
{
  const char* ptr = static_cast<const char*>(uuid_.b);
  // Render verbatim when every byte is one the string ctor accepts:
  // alphanumeric ASCII, '-', '_', or trailing nul padding. Otherwise
  // fall back to UUID hex form. The dispatch is unambiguous because
  // the UUID variant byte (uuid_.b[8]) is always in 0x80-0xBF, which
  // lies outside this printable set.
  auto is_printable_id_char = [](char c) {
    auto uc = static_cast<unsigned char>(c);
    return ::isalnum(uc) || c == '-' || c == '_' || c == '\0';
  };
  if (static_cast<size_t>(
        std::count_if(ptr, ptr + data_size(), is_printable_id_char))
    == data_size()) {
    return (os << std::string(ptr, ::strnlen(ptr, data_size())));
  } else {
    boost::uuids::uuid u;
    assert(u.size() == sizeof(uuid_.b));
    std::copy(uuid_.b, uuid_.b + sizeof(uuid_.b), u.begin());
    return (os << u);
  }
}

std::ostream& craft::operator<<(std::ostream& os, const Id& id)
{
  return id.write(os);
}

std::istream& craft::operator>>(std::istream& is, Id& id)
{
  std::string id_str;
  std::getline(is, id_str);
  id = Id(id_str);
  return is;
}

const craft::Id craft::Id::nil_("");
