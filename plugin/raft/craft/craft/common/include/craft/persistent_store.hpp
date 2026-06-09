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

/** @file persistent_store.hpp
 *
 * Helper interface to persist a buffer into file.
 *
 * Implementations of the interface must guarantee that no partial
 * writes happen.
 */

#ifndef CRAFT_PERSISTENT_STORE_HPP
#define CRAFT_PERSISTENT_STORE_HPP

#include "craft/buffer.hpp"
#include "craft/const_buffer.hpp"

#include <boost/noncopyable.hpp>

#include <string>

namespace craft {
class PersistentStore : private boost::noncopyable {
public:
  virtual ~PersistentStore() { }

  /**
   * Return filename of the underlying storage.
   */
  virtual const std::string& filename() const = 0;

  /**
   * Destroy the underlying storage.
   */
  virtual void destroy() = 0;

  /**
     Return true if the file exists.
  */
  virtual bool exists() const = 0;

  /**
   * Read contents of the storage.
   */
  virtual Buffer read() const = 0;

  /**
   * Write into storage.
   */
  virtual void write(const ConstBuffer& buf) = 0;
};
} // namespace craft

#endif // CRAFT_PERSISTENT_STORE_HPP
