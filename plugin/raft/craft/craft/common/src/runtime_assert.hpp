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

/** @file runtime_assert.hpp

    This file defines macros for assertions which should be always
    enabled. With debug builds, the behavior is to print an error
    message into stderr and abort. With release builds, and exception
    is thrown.
*/

#pragma once
#ifndef CRAFT_RUNTIME_ASSERT_HPP
#define CRAFT_RUNTIME_ASSERT_HPP

#include "craft/logger.hpp"

#include "craft/backtrace.hpp"
#include "craft/exception.hpp"

#ifndef NDEBUG
#include <iostream>
#endif /* NDEBUG */
#include <sstream>


namespace craft {
static inline void runtime_assert_fail(const char* file, const char* function,
  int line, const char* what, const std::string& msg = "")
{
#ifndef NDEBUG
  auto& os = std::cerr;
#else
  std::ostringstream os;
#endif /* NDEBUG */
  os << "runtime assertion failed: " << file << ":" << function << ":" << line
     << ": " << what;
  if (msg != "") {
    os << ": msg: " << msg;
  }
  os << craft::backtrace();
#ifdef NDEBUG
  CRAFT_RUNTIME_ERROR(os.str());
#else
  os << std::endl;
  assert(0);
#endif
}
} // namespace craft

#define runtime_assert(cond_)                                                  \
  if (!(cond_)) {                                                              \
    craft::runtime_assert_fail(                                                \
      __FILE__, __PRETTY_FUNCTION__, __LINE__, #cond_);                        \
  }

#define runtime_assert_msg(cond_, msg_)                                        \
  if (!(cond_)) {                                                              \
    std::ostringstream oss;                                                    \
    oss << msg_;                                                               \
    craft::runtime_assert_fail(                                                \
      __FILE__, __PRETTY_FUNCTION__, __LINE__, #cond_, oss.str());             \
  }

#endif // CRAFT_RUNTIME_ASSERT
