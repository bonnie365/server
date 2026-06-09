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

#include "craft/message_frame.hpp"
#include "craft/id.hpp"

#include <boost/test/unit_test.hpp>

#include <array>
#include <cstring>

namespace {

craft::MessageFrame make_message_frame()
{
  craft::MessageFrame f;
  f.version = 1;
  f.type = craft::MessageFrame::Type::rpc;
  f.flags = 0xabcd;
  f.crc = 0xdeadbeef;
  f.size = 0x12345678;
  f.target = craft::Id::random();
  return f;
}

craft::LogServerFrame make_log_server_frame()
{
  craft::LogServerFrame f;
  f.version = 1;
  f.type = craft::LogServerFrame::Type::single_event;
  f.flags = 0x4321;
  f.crc = 0xcafebabe;
  f.size = 0x09876543;
  return f;
}

} // namespace

BOOST_AUTO_TEST_SUITE(message_frame_test)

BOOST_AUTO_TEST_CASE(message_frame_round_trip)
{
  const auto original = make_message_frame();
  std::array<unsigned char, sizeof(craft::MessageFrame)> buf{};
  craft::serialize_message_frame(original, buf.data());

  craft::MessageFrame restored;
  BOOST_REQUIRE(craft::deserialize_message_frame(buf.data(), restored));
  BOOST_CHECK_EQUAL(restored.version, original.version);
  BOOST_CHECK(restored.type == original.type);
  BOOST_CHECK_EQUAL(restored.flags, original.flags);
  BOOST_CHECK_EQUAL(restored.crc, original.crc);
  BOOST_CHECK_EQUAL(restored.size, original.size);
  BOOST_CHECK(restored.target == original.target);
  /* The serializer writes a real CRC; the deserialized field carries
   * that wire value. */
  BOOST_CHECK_NE(restored.frame_crc, 0u);
}

BOOST_AUTO_TEST_CASE(message_frame_crc_detects_each_byte_flip)
{
  const auto original = make_message_frame();
  std::array<unsigned char, sizeof(craft::MessageFrame)> buf{};
  craft::serialize_message_frame(original, buf.data());

  /* Flipping any byte (including bytes inside the frame_crc slot
   * itself) must cause the frame CRC check to fail. */
  for (std::size_t i = 0; i < buf.size(); ++i) {
    auto corrupted = buf;
    corrupted[i] ^= 0x01;
    craft::MessageFrame f;
    BOOST_CHECK_MESSAGE(
      !craft::deserialize_message_frame(corrupted.data(), f),
      "byte " << i << " flip not detected");
  }
}

BOOST_AUTO_TEST_CASE(message_frame_serialize_ignores_caller_frame_crc)
{
  /* The caller's frame_crc field on input must be ignored: the
   * serializer always recomputes. Two frames that differ only in
   * frame_crc on input must produce identical bytes on the wire. */
  auto a = make_message_frame();
  a.frame_crc = 0;
  auto b = a;
  b.frame_crc = 0xffffffff;

  std::array<unsigned char, sizeof(craft::MessageFrame)> buf_a{}, buf_b{};
  craft::serialize_message_frame(a, buf_a.data());
  craft::serialize_message_frame(b, buf_b.data());
  BOOST_CHECK_EQUAL(std::memcmp(buf_a.data(), buf_b.data(), buf_a.size()), 0);
}

BOOST_AUTO_TEST_CASE(log_server_frame_round_trip)
{
  const auto original = make_log_server_frame();
  std::array<unsigned char, sizeof(craft::LogServerFrame)> buf{};
  craft::serialize_log_server_frame(original, buf.data());

  craft::LogServerFrame restored;
  BOOST_REQUIRE(
    craft::deserialize_log_server_frame(buf.data(), restored));
  BOOST_CHECK_EQUAL(restored.version, original.version);
  BOOST_CHECK(restored.type == original.type);
  BOOST_CHECK_EQUAL(restored.flags, original.flags);
  BOOST_CHECK_EQUAL(restored.crc, original.crc);
  BOOST_CHECK_EQUAL(restored.size, original.size);
  BOOST_CHECK_NE(restored.frame_crc, 0u);
}

BOOST_AUTO_TEST_CASE(log_server_frame_crc_detects_each_byte_flip)
{
  const auto original = make_log_server_frame();
  std::array<unsigned char, sizeof(craft::LogServerFrame)> buf{};
  craft::serialize_log_server_frame(original, buf.data());

  for (std::size_t i = 0; i < buf.size(); ++i) {
    auto corrupted = buf;
    corrupted[i] ^= 0x01;
    craft::LogServerFrame f;
    BOOST_CHECK_MESSAGE(
      !craft::deserialize_log_server_frame(corrupted.data(), f),
      "byte " << i << " flip not detected");
  }
}

BOOST_AUTO_TEST_SUITE_END()
