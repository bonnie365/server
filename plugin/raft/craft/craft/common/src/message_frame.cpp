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

#include "crc.hpp"

#include <array>
#include <cstring>
#include <endian.h>

namespace {

/* Offset of the frame_crc slot in both MessageFrame and LogServerFrame. */
constexpr std::size_t frame_crc_offset = 12;
constexpr std::size_t frame_crc_size = sizeof(uint32_t);

/* Compute CRC32C over the given buffer. The caller is responsible for
 * making sure the frame_crc slot is zero in the buffer that gets hashed,
 * so that both sides agree on the same byte sequence. */
uint32_t compute_frame_crc(const void* buf, std::size_t size)
{
  craft::crc32c c;
  c.process_bytes(buf, size);
  return c.checksum();
}

/* Verify the frame CRC of a serialized frame. Reads the on-wire
 * frame_crc value, then recomputes the CRC over a copy of the buffer
 * with the slot zeroed and compares. */
template <std::size_t FrameSize>
bool verify_frame_crc(const void* buf, uint32_t expected)
{
  std::array<unsigned char, FrameSize> tmp;
  std::memcpy(tmp.data(), buf, FrameSize);
  std::memset(tmp.data() + frame_crc_offset, 0, frame_crc_size);
  return compute_frame_crc(tmp.data(), FrameSize) == expected;
}

} // namespace

void craft::serialize_message_frame(const MessageFrame& f, void* buf)
{
  auto* p = static_cast<unsigned char*>(buf);
  p[0] = f.version;
  p[1] = static_cast<uint8_t>(f.type);
  const uint16_t flags = htole16(f.flags);
  std::memcpy(p + 2, &flags, sizeof(flags));
  const uint32_t crc = htole32(f.crc);
  std::memcpy(p + 4, &crc, sizeof(crc));
  const uint32_t size = htole32(f.size);
  std::memcpy(p + 8, &size, sizeof(size));
  /* Frame CRC slot starts at zero; the value is computed below. */
  std::memset(p + frame_crc_offset, 0, frame_crc_size);
  std::memcpy(p + 16, f.target.data(), 16);
  const uint32_t frame_crc = htole32(compute_frame_crc(p, sizeof(MessageFrame)));
  std::memcpy(p + frame_crc_offset, &frame_crc, frame_crc_size);
}

bool craft::deserialize_message_frame(const void* buf, MessageFrame& f)
{
  const auto* p = static_cast<const unsigned char*>(buf);
  f.version = p[0];
  f.type = static_cast<MessageFrame::Type>(p[1]);
  uint16_t flags;
  std::memcpy(&flags, p + 2, sizeof(flags));
  f.flags = le16toh(flags);
  uint32_t crc;
  std::memcpy(&crc, p + 4, sizeof(crc));
  f.crc = le32toh(crc);
  uint32_t size;
  std::memcpy(&size, p + 8, sizeof(size));
  f.size = le32toh(size);
  uint32_t frame_crc;
  std::memcpy(&frame_crc, p + frame_crc_offset, frame_crc_size);
  f.frame_crc = le32toh(frame_crc);
  f.target = Id(p + 16, 16);
  return verify_frame_crc<sizeof(MessageFrame)>(p, f.frame_crc);
}

void craft::serialize_log_server_frame(const LogServerFrame& f, void* buf)
{
  auto* p = static_cast<unsigned char*>(buf);
  p[0] = f.version;
  p[1] = static_cast<uint8_t>(f.type);
  const uint16_t flags = htole16(f.flags);
  std::memcpy(p + 2, &flags, sizeof(flags));
  const uint32_t crc = htole32(f.crc);
  std::memcpy(p + 4, &crc, sizeof(crc));
  const uint32_t size = htole32(f.size);
  std::memcpy(p + 8, &size, sizeof(size));
  std::memset(p + frame_crc_offset, 0, frame_crc_size);
  const uint32_t frame_crc
    = htole32(compute_frame_crc(p, sizeof(LogServerFrame)));
  std::memcpy(p + frame_crc_offset, &frame_crc, frame_crc_size);
}

bool craft::deserialize_log_server_frame(const void* buf, LogServerFrame& f)
{
  const auto* p = static_cast<const unsigned char*>(buf);
  f.version = p[0];
  f.type = static_cast<LogServerFrame::Type>(p[1]);
  uint16_t flags;
  std::memcpy(&flags, p + 2, sizeof(flags));
  f.flags = le16toh(flags);
  uint32_t crc;
  std::memcpy(&crc, p + 4, sizeof(crc));
  f.crc = le32toh(crc);
  uint32_t size;
  std::memcpy(&size, p + 8, sizeof(size));
  f.size = le32toh(size);
  uint32_t frame_crc;
  std::memcpy(&frame_crc, p + frame_crc_offset, frame_crc_size);
  f.frame_crc = le32toh(frame_crc);
  return verify_frame_crc<sizeof(LogServerFrame)>(p, f.frame_crc);
}
