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

#include "craft/persistent_file_store.hpp"

#include "craft/logger.hpp"
#include "file_handle.hpp"

#include "craft/buffer.hpp"
#include "craft/exception.hpp"

#include <arpa/inet.h> // ntohl()/htonl()
#include <unistd.h>    // fsync()

#include "craft/filesystem.hpp"

#include <cstring> // strerror()

#include <sstream>

craft::PersistentFileStore::PersistentFileStore(
  const std::string& dirname, const std::string& filename)
  : file_name_(dirname + "/" + filename)
{
  if (craft::fs::exists(dirname) == false) {
    if (craft::fs::create_directories(dirname)) {
      log_info() << "Created directory" << dirname;
    } else if (craft::fs::is_directory(dirname) == false) {
      std::ostringstream oss;
      oss << "Could not create data directory '" << dirname
          << "', wile with the same name exists";
      throw RuntimeError(oss.str());
    }
  }
}

bool craft::PersistentFileStore::exists() const
{
  return ::access(file_name_.c_str(), F_OK) != -1;
}

void craft::PersistentFileStore::write(const ConstBuffer& buf)
{
  std::string tmp_file(file_name_ + ".tmp");
  craft::file_handle fh(tmp_file, "w");
  if (fwrite(buf.data(), buf.size(), 1, fh.file()) != 1) {
    std::ostringstream oss;
    oss << "failed to write persistent state: "
        << ::strerror(ferror(fh.file()));
    log_error() << oss.str();
    throw RuntimeError(oss.str());
  }

  if (fsync(fileno(fh.file())) != 0) {
    const int err_no = errno;
    std::ostringstream oss;
    oss << "failed to flush persistent state: " << ::strerror(err_no);
    log_error() << oss.str();
    throw RuntimeError(oss.str());
  }

  fh.close();

  int err(rename(tmp_file.c_str(), file_name_.c_str()));

  if (err != 0) {
    const int err_no = errno;
    std::ostringstream oss;
    oss << "failed to rename persistent state file " << tmp_file << " -> "
        << file_name_ << ::strerror(err_no);
    log_error() << oss.str();
    throw RuntimeError(oss.str());
  }
}

craft::Buffer craft::PersistentFileStore::read() const
{
  craft::file_handle fh(file_name_, "r");

  Buffer buf;
  char tmp_buf[128];

  while (size_t len = fread(tmp_buf, 1, sizeof(tmp_buf), fh.file())) {
    if (len < sizeof(tmp_buf) && ferror(fh.file())) {
      std::ostringstream oss;
      oss << "failed to read persistent state: "
          << ::strerror(ferror(fh.file()));
      log_error() << oss.str();
      throw RuntimeError(oss.str());
    }
    buf.append(tmp_buf, len);
    if (feof(fh.file()))
      break;
  }
  return buf;
}

void craft::PersistentFileStore::destroy()
{
  if (unlink(file_name_.c_str()) != 0) {
    int err(errno);
    log_warning() << "Failed to unlink file: " << file_name_ << ": "
                  << ::strerror(err);
  }
}
