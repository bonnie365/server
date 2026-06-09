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

#include "craft/logger.hpp"
#include "crc.hpp"

#include "craft/byte.hpp"

#include "disable_warnings.hpp"

#include <boost/crc.hpp>

#include <chrono>
#include <numeric>

#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(crc32c_test_one_block)
{
  std::vector<unsigned char> vec;
  for (size_t i(0); i < 1024; ++i) {
    vec.push_back(static_cast<unsigned char>(i));
  }

  craft::crc32c crc32c;
  crc32c.process_bytes(&vec[0], vec.size());
  unsigned long checksum(crc32c.checksum());

  boost::crc_optimal<craft::crc32c::bit_count,
    craft::crc32c::truncated_polynomial, craft::crc32c::initial_remainder,
    craft::crc32c::final_xor, true, true>
    reference_crc32c;
  reference_crc32c.process_bytes(&vec[0], vec.size());

  unsigned long reference_checksum(reference_crc32c.checksum());

  BOOST_REQUIRE_MESSAGE(checksum == reference_checksum,
    "checksum: " << checksum << " reference_checksum: " << reference_checksum);
}

BOOST_AUTO_TEST_CASE(crc32c_test_two_blocks)
{
  std::vector<unsigned char> vec;
  for (size_t i(0); i < 1024; ++i) {
    vec.push_back(static_cast<unsigned char>(i));
  }

  craft::crc32c crc32c;
  crc32c.process_bytes(&vec[0], vec.size() / 2);
  crc32c.process_bytes(&vec[0] + vec.size() / 2, vec.size() / 2);
  unsigned long checksum(crc32c.checksum());

  crc32c.reset();
  crc32c.process_bytes(&vec[0], vec.size());
  unsigned long checksum2(crc32c.checksum());

  BOOST_REQUIRE(checksum == checksum2);

  boost::crc_optimal<craft::crc32c::bit_count,
    craft::crc32c::truncated_polynomial, craft::crc32c::initial_remainder,
    craft::crc32c::final_xor, true, true>
    reference_crc32c;
  reference_crc32c.process_bytes(&vec[0], vec.size() / 2);
  reference_crc32c.process_bytes(&vec[0] + vec.size() / 2, vec.size() / 2);

  unsigned long reference_checksum(reference_crc32c.checksum());

  BOOST_REQUIRE_MESSAGE(checksum == reference_checksum,
    "checksum: " << checksum << " reference_checksum: " << reference_checksum);
}

void test_buffer_common(size_t size)
{
  craft::log_info() << "Size: " << size;
  std::vector<craft::Byte> buf(size);
  std::iota(buf.begin(), buf.end(), 0);
  craft::crc32c crc32c;
  crc32c.process_bytes(buf.data(), buf.size());
  boost::crc_optimal<craft::crc32c::bit_count,
    craft::crc32c::truncated_polynomial, craft::crc32c::initial_remainder,
    craft::crc32c::final_xor, true, true>
    reference_crc32c;
  reference_crc32c.process_bytes(buf.data(), buf.size());
  BOOST_REQUIRE(crc32c.checksum() == reference_crc32c.checksum());
}

// Test buffer sizes up to 32 to detect edge cases with ASAN etc.
BOOST_AUTO_TEST_CASE(test_buffers_up_to_32)
{
  for (size_t i { 0 }; i <= 32; ++i) {
    test_buffer_common(i);
  }
}
