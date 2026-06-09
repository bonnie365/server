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

/** @file error_code.hpp
 *
 * Error codes for Craft library.
 *
 * The error code is a type alias for boost::system::error_code. The boost
 * is used because of dependencies to boost libraries.
 */

#ifndef CRAFT_ERROR_CODE_HPP
#define CRAFT_ERROR_CODE_HPP

#include <system_error>

namespace craft {
using ErrorCode = std::error_code;
/* For backwards compatibility with old coding style, to be removed*/
using error_code = ErrorCode;
using errc = std::errc;

static inline ErrorCode make_system_error_code(int system_error) {
  return ErrorCode{system_error, std::system_category()};
}

} // namespace craft

#endif // CRAFT_ERROR_CODE_HPP
