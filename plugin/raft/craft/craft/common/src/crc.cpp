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

#include "crc.hpp"

#include <boost/crc.hpp>

#include <cassert>

#ifdef CRAFT_HAVE_SSE42
#include "cpuid.hpp"
#include "smmintrin.h"
#endif

#ifdef CRAFT_HAVE_SSE42
static inline size_t remaining(
  const void* bytes, const unsigned char* ptr, size_t len)
{
  assert(ptr >= bytes);
  assert(len
    >= static_cast<size_t>(ptr - (static_cast<const unsigned char*>(bytes))));
  return len
    - static_cast<size_t>((ptr - static_cast<const unsigned char*>(bytes)));
}

static unsigned int crc32c_acc(
  unsigned int checksum, const void* bytes, size_t len)
{
  const unsigned char* ptr(reinterpret_cast<const unsigned char*>(bytes));

  size_t i(0);

  // Checksum byte-by-byte until desired alignment is reached
  for (; reinterpret_cast<unsigned long long>(ptr) & 0x7 && i < len; ++i) {
    checksum = _mm_crc32_u8(checksum, *ptr);
    ++ptr;
  }

  uint64_t c64 = checksum;
  while (remaining(bytes, ptr, len) / 8 > 0) {
    c64 = _mm_crc32_u64(c64, *reinterpret_cast<const uint64_t*>(ptr));
    ptr += 8;
  }
  checksum = static_cast<unsigned int>(c64);

  switch (remaining(bytes, ptr, len)) {
  case 7:
    checksum = _mm_crc32_u32(checksum, *reinterpret_cast<const uint32_t*>(ptr));
    ptr += 4;
    // fall through
  case 3:
    checksum = _mm_crc32_u16(checksum, *reinterpret_cast<const uint16_t*>(ptr));
    ptr += 2;
    // fall through
  case 1:
    checksum = _mm_crc32_u8(checksum, *ptr);
    ptr += 1;
    break;
  case 6:
    checksum = _mm_crc32_u32(checksum, *reinterpret_cast<const uint32_t*>(ptr));
    ptr += 4;
    // fall through
  case 2:
    checksum = _mm_crc32_u16(checksum, *reinterpret_cast<const uint16_t*>(ptr));
    ptr += 2;
    break;
  case 5:
    checksum = _mm_crc32_u32(checksum, *reinterpret_cast<const uint32_t*>(ptr));
    ptr += 4;
    checksum = _mm_crc32_u8(checksum, *ptr);
    ptr += 1;
    break;
  case 4:
    checksum = _mm_crc32_u32(checksum, *reinterpret_cast<const uint32_t*>(ptr));
    ptr += 4;
    break;
  case 0:
    break;
  default:
    assert(0);
    break;
  }

  assert(size_t(ptr - static_cast<const unsigned char*>(bytes)) == len);

  return checksum;
}
#endif

static unsigned int crc32c_default(
  unsigned int checksum, const void* buffer, size_t byte_count)
{
  boost::crc_optimal<craft::crc32c::bit_count,
    craft::crc32c::truncated_polynomial, 0, 0, true, false>
    crc32c(checksum);
  crc32c.process_bytes(buffer, byte_count);
  return crc32c.checksum();
}

static unsigned int crc32c_default_finalize(unsigned int checksum)
{
  boost::crc_optimal<craft::crc32c::bit_count,
    craft::crc32c::truncated_polynomial, 0, craft::crc32c::final_xor, false,
    true>
    crc32c(checksum);
  return crc32c.checksum();
}

#ifdef CRAFT_HAVE_SSE42
static bool crc32c_accelerated([]() {
  craft::cpuid cpuid(1);
  if ((cpuid.ecx() & (1 << 20))) {
    return true;
  }
  return false;
}());
#endif

void craft::crc32c::process_bytes(const void* buffer, size_t byte_count)
{
#ifdef CRAFT_HAVE_SSE42
  if (crc32c_accelerated == true) {
    checksum_ = crc32c_acc(checksum_, buffer, byte_count);
  } else {
    checksum_ = crc32c_default(checksum_, buffer, byte_count);
  }
#else
  checksum_ = crc32c_default(checksum_, buffer, byte_count);
#endif
}

unsigned int craft::crc32c::checksum() const
{
#ifdef CRAFT_HAVE_SSE42
  if (crc32c_accelerated == true) {
    return (checksum_ ^ final_xor);
  } else {
    return crc32c_default_finalize(checksum_);
  }
#else
  return crc32c_default_finalize(checksum_);
#endif
}

std::string craft::crc32c::detail()
{
#ifdef CRAFT_HAVE_SSE42
  return (crc32c_accelerated == true ? "accelerated" : "default");
#else
  return "default";
#endif
}
