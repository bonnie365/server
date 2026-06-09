/*
 * Copyright (C) 2026 MariaDB plc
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

#ifndef CRAFT_FILESYSTEM_HPP
#define CRAFT_FILESYSTEM_HPP

/*
 * Compatibility layer for C++17 <filesystem>.
 *
 * libstdc++ only ships <filesystem> starting with GCC 8. On toolchains
 * stuck with an older default compiler (e.g. openSUSE Leap 15's GCC
 * 7.5.0), CRAFT_USE_EXPERIMENTAL_FILESYSTEM is defined by
 * cmake/boost.cmake (based on a compile-time check for <filesystem>) and
 * this header falls back to the Filesystem TS in
 * <experimental/filesystem>. That TS exposes the same API under
 * std::experimental::filesystem -- including the same std::error_code and
 * the same scoped perms enum names (owner_exec, none) -- so the two
 * branches differ only in the namespace they pull in. Code should use
 * craft::fs::... instead of std::filesystem::... throughout.
 */

#include <system_error>

#ifdef CRAFT_USE_EXPERIMENTAL_FILESYSTEM
#include <experimental/filesystem>
#else
#include <filesystem>
#endif

namespace craft {
namespace fs {
#ifdef CRAFT_USE_EXPERIMENTAL_FILESYSTEM
using namespace std::experimental::filesystem;
#else
using namespace std::filesystem;
#endif
using error_code = std::error_code;

inline bool is_executable(const file_status& status)
{
  return (status.permissions() &
          (perms::owner_exec | perms::group_exec | perms::others_exec)) !=
         perms::none;
}
}  // namespace fs
}  // namespace craft

#endif /* CRAFT_FILESYSTEM_HPP */
