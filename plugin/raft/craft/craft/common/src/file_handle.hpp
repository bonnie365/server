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

//
// RAII style file handle. During construction C FILE handle
// is opened and can be accessed via file() accessor. File
// is automatically closed during destruction if not closed
// already.
//

#pragma once
#ifndef CRAFT_FILE_HANDLE_HPP
#define CRAFT_FILE_HANDLE_HPP

#include <string>

namespace craft {
class file_handle {
public:
  file_handle(const std::string& file_name, const char* mode);
  ~file_handle();
  void close();
  FILE* file() { return file_; }

private:
  file_handle(const file_handle&) = delete;
  file_handle& operator=(const file_handle&) = delete;

  FILE* file_;
};
} // namespace craft

#endif // CRAFT_FILE_HANDLE_HPP
