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

#ifndef CRAFT_PERSISTENT_FILE_STORE_HPP
#define CRAFT_PERSISTENT_FILE_STORE_HPP

#include "craft/persistent_store.hpp"

#include <string>

namespace craft {
class PersistentFileStore : public PersistentStore {
public:
  PersistentFileStore(const std::string& dirname, const std::string& filename);
  const std::string& filename() const override { return file_name_; }
  void destroy() override;
  bool exists() const override;
  Buffer read() const override;
  void write(const ConstBuffer& buf) override;

private:
  std::string file_name_;
};
} // namespace craft

#endif // CRAFT_PERSISTENT_FILE_STORE_HPP
