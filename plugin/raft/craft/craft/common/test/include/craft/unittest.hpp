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

/** @file unittest.hpp
 *
 * Helper methods for setting up environment for unit tests.
 */

#include <string>

namespace craft {
namespace unittest {
  /**
   * Set up environment for unit test. By convention, recognized
   * arguments passed from command line are:
   *
   * --craft-log-file
   *   - File name to write log into, or
   *   - Empty value to write everything into stdout.
   * --craft-log-level
   *   - See logger.hpp for log level format string.
   *
   * Return true in case of success, false in case of error.
   */
  bool setup_env(int argc, char* argv[], const std::string& unit);
} // namespace unittest
} // namespace craft
