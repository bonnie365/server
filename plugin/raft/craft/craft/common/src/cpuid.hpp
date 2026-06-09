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
// Helper class to read CPUID. For details, see
// https://en.wikipedia.org/wiki/CPUID
//

#pragma once
#ifndef CRAFT_CPUID_HPP
#define CRAFT_CPUID_HPP

#include <cpuid.h>
#include <cstdint>

namespace craft {
class cpuid {
public:
  cpuid(unsigned int i)
    : eax_()
    , ebx_()
    , ecx_()
    , edx_()
  {
    if (!__get_cpuid(i, &eax_, &ebx_, &ecx_, &edx_)) {
      fprintf(stderr, "Warning: CPUID request %u unsupported\n", i);
    }
  }

  uint32_t eax() const { return eax_; }
  uint32_t ebx() const { return ebx_; }
  uint32_t ecx() const { return ecx_; }
  uint32_t edx() const { return edx_; }

private:
  uint32_t eax_;
  uint32_t ebx_;
  uint32_t ecx_;
  uint32_t edx_;
};
} // namespace craft

#endif // CRAFT_CPUID_HPP
