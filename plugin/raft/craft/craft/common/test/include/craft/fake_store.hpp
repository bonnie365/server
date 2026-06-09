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

/** @file fake_store.hpp
 *
 * Test double for persistent store.
 */

#ifndef CRAFT_FAKE_STORE_HPP
#define CRAFT_FAKE_STORE_HPP

#include "craft/logger.hpp"
#include "craft/persistent_store.hpp"

#include "craft/buffer.hpp"

#include <string>

namespace craft {
class fake_store : public PersistentStore {
public:
  // Persistent store interface
  const std::string& filename() const override { return filename_; }
  void destroy() override { buffer_.clear(); }
  bool exists() const override { return ! buffer_.empty(); }
  Buffer read() const override
  {
    Buffer ret;
    ret.append(buffer_.data(), buffer_.size());
    return ret;
  }
  void write(const ConstBuffer& buf) override
  {
    buffer_.assign(buf.data(), buf.size());
    LOG_DEBUG_F("fake_store") << "Wrote fake store contents: " << buffer_;
  }

  // Helper methods
  const std::string buffer() const { return buffer_; }

private:
  std::string filename_ { "fake" };
  std::string buffer_ {};
};

using FakeStore = fake_store;
} // namespace craft
#endif // CRAFT_FAKE_STORE_HPP
