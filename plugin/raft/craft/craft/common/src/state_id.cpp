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

#include "craft/state_id.hpp"

#include "craft/exception.hpp"

#include <boost/lexical_cast.hpp>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>

#include <sstream>

craft::StateId::StateId()
{
  static_assert(
    boost::uuids::uuid::static_size() == sizeof(craft::StateId::data_),
    "Data size does not match boost UUID static size.");
  memset(data_, 0, sizeof(data_));
}

craft::StateId::StateId(const std::string& str)
try {
  auto uuid = boost::lexical_cast<boost::uuids::uuid>(str);
  std::copy(uuid.begin(), uuid.end(), data_);
} catch (const std::exception& e) {
  CRAFT_THROW_ERROR(InvalidArgument, "Invalid state ID: " + str);
}

craft::StateId::StateId(const void* ptr, size_t ptr_size)
{
  if (ptr_size != size()) {
    std::ostringstream os;
    os << "Invalid size passed to StateId constructor " << ptr_size
       << ", expected " << size();
    throw InvalidArgument { os.str() };
  }
  auto* bptr = static_cast<const Byte*>(ptr);
  std::copy(bptr, bptr + ptr_size, data_);
}

craft::StateId craft::StateId::random()
{
  auto uuid = boost::uuids::random_generator()();
  return { uuid.begin(), uuid.static_size() };
}

std::string craft::StateId::to_string() const
{
  std::ostringstream os;
  os << *this;
  return os.str();
}

std::ostream& craft::operator<<(std::ostream& os, const StateId& state_id)
{
  boost::uuids::uuid uuid;
  std::copy(state_id.data(), state_id.data() + state_id.size(), uuid.begin());
  return (os << uuid);
}
