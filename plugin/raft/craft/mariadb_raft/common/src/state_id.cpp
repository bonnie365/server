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

#include "mraft/state_id.hpp"

#include "craft/logger.hpp"
#include "craft/persistent_file_store.hpp"
#include "craft/ptree.hpp"

#include <sstream>

static const char *state_field_name = "state_id";
static craft::StateId cached_state_id;

craft::StateId mraft::get_state_id(
  const std::string& data_dir, const std::string& file_name)
{
  if (!cached_state_id.is_nil())
  {
    LOG_DEBUG_F("mraft_state_id") << "Return cached state id " << cached_state_id;
    return cached_state_id;
  }

  craft::PersistentFileStore store{data_dir, file_name};
  craft::Ptree state;

  try {
    auto buf = store.read();
    if (! buf.empty()) {
      const std::string str{ buf.data(), buf.size() };
      std::istringstream iss{str};
      LOG_DEBUG_F("mraft_state_id") << "Reading state file: " << str;
      craft::read_ini(iss, state);
    }
  } catch (const craft::FileNotFound&) { }

  if (state.find(state_field_name) != state.not_found())
  {
    LOG_DEBUG_F("mraft_state_id") << "State field found "
                                << state.get<std::string>(state_field_name);
    return {state.get<std::string>(state_field_name)};
  }

  cached_state_id = craft::StateId::random();
  state.put(state_field_name, cached_state_id.to_string());

  LOG_DEBUG_F("mraft_state_id") << "Generated a new state id "
                              << state.get<std::string>(state_field_name);

  std::ostringstream oss;
  craft::write_ini(oss, state);
  const auto& str = oss.str();
  store.write(craft::ConstBuffer{str.data(), str.size()});

  return cached_state_id;
}
