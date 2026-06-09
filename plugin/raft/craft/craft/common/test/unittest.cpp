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

#include "craft/unittest.hpp"

#include "craft/capnp_helpers.hpp"
#include "craft/logger.hpp"

#include <cstring>

#include <fstream>
#include <iostream>
#include <string>

static std::string log_file_name;
static std::ofstream log_file;
static std::string log_config;

static void log_fn(int level, const std::string& msg)
{
  log_file << craft::Logger::to_c_string(
    static_cast<enum craft::Logger::level>(level))
           << ": " << msg << std::endl;
}

static bool parse_arg(const std::string& arg)
{
  const std::string delim("=");
  auto delim_pos(arg.find(delim));
  const auto parm(arg.substr(0, delim_pos));
  std::string val;
  if (delim_pos != std::string::npos) {
    val = arg.substr(delim_pos + 1);
  }

  if (parm == "--craft-log-file") {
    log_file_name = val;
  } else if (parm == "--craft-log-config") {
    log_config = val;
  } else {
    std::cerr << "Error: Unknown argument " << arg << std::endl;
    return false;
  }
  return true;
}

bool craft::unittest::setup_env(int argc, char* argv[], const std::string& unit)
{
  log_file_name = unit + "_test.log";
  for (int i(1); i < argc; ++i) {
    if (! parse_arg(argv[i])) {
      return false;
    }
  }

  if (log_file_name.size()) {
    log_file.open(log_file_name);
    if (!log_file) {
      int err(errno);
      std::cerr << "Failed to open '" << log_file_name << "': '"
                << ::strerror(err) << "'" << std::endl;
      return false;
    }
    std::cout << "Writing  log into '" << log_file_name << "'" << std::endl;
    craft::Logger::logger_fn(log_fn);
  }

  if (log_config.size()) {
    std::cout << "Setting log config '" << log_config << "'" << std::endl;
    craft::Logger::config(log_config);
  }

  /* Capnp field handlers must be initialized exactly once per process.
   * Do it here for unit tests. */
  init_field_handlers();

  return true;
}
