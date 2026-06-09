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

#include "craft/client_persistent_state.hpp"
#include "craft/logger.hpp"
#include "craft/ptree.hpp"

#include <boost/exception/diagnostic_information.hpp>


void craft::ClientPersistentState::write(
  const Id& id, IncarnationId incarnation) try
{
  Ptree state;

  try {
    auto buf = persistent_store_.read();
    LOG_DEBUG_F("client_persistent_state")
      << "Write state, read: " << std::string { buf.data(), buf.size() };
    if (! buf.empty()) {
      const std::string str{ buf.data(), buf.size() };
      std::istringstream iss{str};
      read_ini(iss, state);
    }
  } catch (const FileNotFound&) {
  }

  state.put(section_ + ".id", id.to_string());
  state.put(section_ + ".incarnation", incarnation.get());
  std::ostringstream oss;
  write_ini(oss, state);
  const auto& str { oss.str() };
  persistent_store_.write(ConstBuffer { str.data(), str.size() });
  id_ = id;
  incarnation_ = incarnation;
} catch (const boost::exception& e) {
  craft::log_error() << "Failed to write client persistent state: "
                     << boost::diagnostic_information(e);
  throw;
}

void craft::ClientPersistentState::read()
try {
  auto buf { persistent_store_.read() };
  if (buf.empty()) {
    throw FileNotFound{};
  }
  Ptree state;
  const std::string str{buf.data(), buf.size()};
  std::istringstream iss{str};
  LOG_DEBUG_F("client_persistent_state") << "Read state: " << str;
  read_ini(iss, state);
  if (state.find(section_) == state.not_found()) {
    throw FileNotFound();
  }
  id_ = Id { state.get<std::string>(section_ + ".id") };
  LOG_DEBUG_F("client_persistent_state") << id_;
  incarnation_
    = IncarnationId { state.get<int64_t>(section_ + ".incarnation") };
} catch (const boost::exception& e) {
  /* How to treat file which is not parseable? */
  craft::log_error() << "Failed to read client persistent state: "
                     << boost::diagnostic_information(e);
  throw FileNotFound {};
}
