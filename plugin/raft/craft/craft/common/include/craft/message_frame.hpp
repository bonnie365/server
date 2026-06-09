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

#pragma once
#ifndef CRAFT_MESSAGE_FRAME_HPP
#define CRAFT_MESSAGE_FRAME_HPP

#include "craft/id.hpp"

#include <cstdint>

namespace craft {

/*!
 * Message frame header for TCP connections.
 *
 * On the wire, the frame is protected by two CRC32C checksums:
 *   - `crc` covers the variable-length payload that follows the frame.
 *   - `frame_crc` covers the 32-byte frame itself (with the
 *     `frame_crc` slot treated as zero during the computation), so
 *     header corruption — including bit-flips in `crc`, `size`,
 *     `target`, `flags`, `type`, or `version` — is detected.
 */
struct MessageFrame {
  /*!
   * Message type enumeration
   */
  enum Type : uint8_t {
    /*! RPC message. */
    rpc = 1,
    /*! Keepalive message */
    keepalive = 2,
    /*! Internal RPC message (Server-Server) */
    internal_rpc = 3,
    /*! Relayed broadcast message */
    relayed_broadcast = 4
  };

  /* 0 */
  uint8_t version = 1;
  /* 1 */
  Type type = {};
  /* 2 */
  uint16_t flags = 0;
  /* 4 */
  uint32_t crc = 0;
  /* 8 */
  uint32_t size = 0;
  /* 12 */
  uint32_t frame_crc = 0;
  /* 16 */
  Id target = {};
};

static_assert(sizeof(MessageFrame) == 32, "MessageFrame size not equal to 32");

/*! Serialize a MessageFrame to a 32-byte little-endian buffer.
 *
 * Computes `frame_crc` over the serialized frame (with the frame_crc
 * slot zeroed during the computation) and writes the result into the
 * slot. The caller's `f.frame_crc` value is ignored.
 */
void serialize_message_frame(const MessageFrame& f, void* buf);

/*! Deserialize a MessageFrame from a 32-byte little-endian buffer.
 *
 * Populates `f` from the buffer and verifies the frame CRC. Returns
 * `true` if the frame CRC matches, `false` otherwise. The fields of
 * `f` are populated in either case so the caller can inspect them
 * (including the wire-level `frame_crc`).
 */
[[nodiscard]] bool deserialize_message_frame(const void* buf, MessageFrame& f);

/*!
 * Log server frame header for event streaming.
 *
 * Same dual-CRC scheme as MessageFrame: `crc` covers the payload,
 * `frame_crc` covers the 16-byte frame.
 */
struct LogServerFrame {
  /*!
   * Frame type enumeration
   */
  enum Type : uint8_t {
    /*! Single LogServerEvent */
    single_event = 0
  };

  /* 0 */
  uint8_t version = 1;
  /* 1 */
  Type type = single_event;
  /* 2 */
  uint16_t flags = 0;
  /* 4 */
  uint32_t crc = 0;
  /* 8 */
  uint32_t size = 0;
  /* 12 */
  uint32_t frame_crc = 0;
};  // 16 bytes total

static_assert(sizeof(LogServerFrame) == 16, "LogServerFrame size not equal to 16");

/*! Serialize a LogServerFrame to a 16-byte little-endian buffer.
 *
 * Computes `frame_crc` over the serialized frame (with the frame_crc
 * slot zeroed during the computation). The caller's `f.frame_crc` is
 * ignored.
 */
void serialize_log_server_frame(const LogServerFrame& f, void* buf);

/*! Deserialize a LogServerFrame from a 16-byte little-endian buffer.
 *
 * Returns `true` if the frame CRC matches, `false` otherwise. Fields
 * of `f` are populated in either case.
 */
[[nodiscard]] bool deserialize_log_server_frame(
  const void* buf, LogServerFrame& f);

} // namespace craft
#endif // CRAFT_MESSAGE_FRAME_HPP
