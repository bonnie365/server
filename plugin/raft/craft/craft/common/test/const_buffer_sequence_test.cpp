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

#include "craft/const_buffer_sequence.hpp"

#include <boost/test/unit_test.hpp>

#include <vector>

namespace {
struct ConstBufferSequenceFixture {
  std::vector<std::shared_ptr<const craft::Buffer>> buffers{};
  craft::ConstBufferSequence cbs {};
  craft::ConstBuffer make_buffer(size_t size)
  {
    auto ret = std::make_shared<craft::Buffer>();
    ret->resize(size);
    std::iota(ret->data(), ret->data() + ret->size(), 0);
    // Keep in vector to avoid going out of scope during the test
    buffers.push_back(ret);
    return craft::ConstBuffer(ret->data(), ret->size());
  }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(
  const_buffer_sequence_append, ConstBufferSequenceFixture)
{
  auto buf1 = make_buffer(30);
  cbs.append(buf1);
  BOOST_REQUIRE_EQUAL(cbs.size(), 30);
  auto bufs = cbs.buffers();
  BOOST_REQUIRE_EQUAL(bufs.size(), 1);

  auto buf2 = make_buffer(25);
  cbs.append(buf2);
  BOOST_REQUIRE_EQUAL(cbs.size(), 55);
  bufs = cbs.buffers();
  BOOST_REQUIRE_EQUAL(bufs.size(), 2);
}

BOOST_FIXTURE_TEST_CASE(
  const_buffer_sequence_consume_whole, ConstBufferSequenceFixture)
{
  auto buf = make_buffer(20);
  cbs.append(buf);
  cbs.consume(20);
  BOOST_REQUIRE_EQUAL(cbs.size(), 0);
  BOOST_REQUIRE_EQUAL(cbs.buffers().size(), 0);
}

BOOST_FIXTURE_TEST_CASE(
  const_buffer_sequence_consume_part, ConstBufferSequenceFixture)
{
  auto buf = make_buffer(20);
  cbs.append(buf);
  cbs.consume(15);
  BOOST_REQUIRE_EQUAL(cbs.size(), 5);
  const auto bufs = cbs.buffers();
  BOOST_REQUIRE_EQUAL(bufs.size(), 1);
  BOOST_REQUIRE_EQUAL(bufs[0].size(), 5);
  BOOST_REQUIRE_EQUAL(static_cast<const void*>(bufs[0].data()),
    static_cast<const void*>(buf.data() + 15));
}

BOOST_FIXTURE_TEST_CASE(
  const_buffer_sequence_consume_one_and_part, ConstBufferSequenceFixture)
{
  auto buf1 = make_buffer(20);
  cbs.append(buf1);
  auto buf2 = make_buffer(30);
  cbs.append(buf2);
  cbs.consume(30);
  BOOST_REQUIRE_EQUAL(cbs.size(), 20);
  const auto bufs = cbs.buffers();
  BOOST_REQUIRE_EQUAL(bufs.size(), 1);
  BOOST_REQUIRE_EQUAL(bufs[0].size(), 20);
  BOOST_REQUIRE_EQUAL(static_cast<const void*>(bufs[0].data()),
    static_cast<const void*>(buf2.data() + 10));
}

BOOST_FIXTURE_TEST_CASE(
  const_buffer_sequence_for_each_whole, ConstBufferSequenceFixture)
{
  cbs.append(make_buffer(25));
  size_t count = 0;
  cbs.for_each([&count](const auto& buf) {
    ++count;
    BOOST_REQUIRE_EQUAL(buf.size(), 25);
    return true;
  });
  BOOST_REQUIRE_EQUAL(count, 1);
}

BOOST_FIXTURE_TEST_CASE(
  const_buffer_sequence_for_each_consumed, ConstBufferSequenceFixture)
{
  cbs.append(make_buffer(15));
  cbs.append(make_buffer(20));
  cbs.consume(10);
  size_t count = 0;
  cbs.for_each([&count](const auto& buf) {
    switch (count) {
    case 0:
      BOOST_REQUIRE_EQUAL(buf.size(), 5);
      BOOST_REQUIRE_EQUAL(buf.data()[0], 10);
      break;
    case 1:
      BOOST_REQUIRE_EQUAL(buf.size(), 20);
      BOOST_REQUIRE_EQUAL(buf.data()[0], 0);
      break;
    default:
      BOOST_ERROR("Unexpected number of buffers");
    }
    ++count;
    return true;
  });
  BOOST_REQUIRE_EQUAL(count, 2);
}
