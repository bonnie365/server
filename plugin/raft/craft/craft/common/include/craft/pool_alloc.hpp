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

#ifndef CRAFT_CRAFT_POOL_ALLOC_HPP
#define CRAFT_CRAFT_POOL_ALLOC_HPP

#include <boost/pool/pool_alloc.hpp>

#include <memory> // std::shared_ptr<>

namespace craft {
template <typename T> using pool_alloc_type = boost::fast_pool_allocator<T>;

template <typename T> class pool_alloc {
public:
  template <typename... Args>
  static std::shared_ptr<T> allocate_shared(Args&&... args)
  {
    return std::allocate_shared<T, pool_alloc_type<T>>(
      craft::pool_alloc<T>::allocator_, args...);
  }

private:
  static pool_alloc_type<T> allocator_;
};

template <typename T> pool_alloc_type<T> craft::pool_alloc<T>::allocator_;
} // namespace craft

#endif // CRAFT_CRAFT_POOL_ALLOC_HPP
