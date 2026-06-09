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

#include "file_handle.hpp"
#include "craft/logger.hpp"

#include <unistd.h>

#include <cstdio>
#include <cstring>

craft::file_handle::file_handle(const std::string& file_name, const char* mode)
  : file_()
{
  if (mode && mode[0] == 'r' && access(file_name.c_str(), F_OK) != 0) {
    int err(errno);
    switch (err) {
    case ENOENT:
      throw FileNotFound();
    default: {
      std::ostringstream oss;
      oss << "Failed to access file: '" << file_name
          << "': " << ::strerror(err);
      throw RuntimeError(oss.str());
    }
    }
  }

  file_ = std::fopen(file_name.c_str(), mode);
  if (file_ == nullptr) {
    int const err = errno;
    std::ostringstream oss;
    oss << "failed to open file '" << file_name << "' in mode " << mode << ": "
        << ::strerror(err);
    log_error() << oss.str();
    throw RuntimeError(oss.str());
  }
}

craft::file_handle::~file_handle()
{
  if (file_ != nullptr) {
    std::fclose(file_);
  }
}

void craft::file_handle::close()
{
  fclose(file_);
  file_ = nullptr;
}
