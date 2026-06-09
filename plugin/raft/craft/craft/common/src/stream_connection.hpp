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

#ifndef CRAFT_STREAM_CONNECTION_HPP
#define CRAFT_STREAM_CONNECTION_HPP

#include "craft/io_service_handler.hpp"
#include "craft/message_frame.hpp" // MessageFrame::Type

#include <functional>
#include <optional>
#include <string>

namespace craft {
class StreamConnection {
public:
  virtual ~StreamConnection() = default;
  /**
   * Start an asynchronous connect.
   *
   * @param remote_endpoint Connection point to initiate the connection to.
   * @param bind_address Optional local bind address for the connection.
   */
  virtual void async_connect(
    const Address& remote_endpoint, std::optional<Address> bind_address)
    = 0;

  /**
   * Close the connection.
   */
  virtual void close() = 0;

  /**
   * Signal connection that the handshake sequence is over
   * and the connection should start operating in RPC mode.
   */
  virtual void become_established() = 0;

  /**
   * Convert the connection to io_service::connection_handle
   * which can be passed to handler function. See io_service
   * for details.
   */
  virtual std::shared_ptr<IoService::connection_handle>
  convert_to_connection_handle() = 0;

  /**
   * Send keepalive message to remote endpoint.
   *
   * @param force If true, always send the keepalive even if there
   *              are pending messages to be sent.
   *
   */
  virtual void keepalive(bool force) = 0;

  /**
   * Send handshake response.
   *
   * @param handshake_response Response string
   * @param success Whether the response denotes success
   */
  virtual int send_handshake_response(
    const std::string& handshake_response, bool success)
    = 0;

  /**
   * Start an asynchronous write for Buffer.
   */
  virtual void async_send(const Id&, const std::shared_ptr<const Buffer>&,
    MessageFrame::Type message_type = MessageFrame::Type::rpc)
    = 0;
};
} // namespace craft

#endif // CRAFT_STREAM_CONNECTION_hPP
