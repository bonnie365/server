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

#ifndef CRAFT_WIRE_PROTOCOL_HPP
#define CRAFT_WIRE_PROTOCOL_HPP

#include "craft/io_service.hpp"         // rest
#include "craft/io_service_handler.hpp" // service_list

#include "craft/cluster_name.hpp"
#include "craft/rest.hpp"
#include "craft/rpc.hpp"
#include "craft/message_frame.hpp"

#include "rpc_dispatch.hpp"

#include <optional>

namespace craft {

/* Helper class to parse handshake response from json string.  */
class handshake_response {
public:
  enum status { success, failure };

  handshake_response()
    : status_()
    , message_()
  {
  }
  handshake_response(
    enum status status, const std::string& message)
    : status_(status)
    , message_(message)
  {
  }

  enum status status() const { return status_; }
  const std::string& message() const { return message_; }
private:
  enum status status_;
  std::string message_;
};

void append(const craft::handshake_response&, std::string&);
size_t read(const std::string&, size_t, craft::handshake_response&);

class StreamConnection; // forward

class Parser {
public:
  Parser() { }
  virtual ~Parser() { }
  /**
   *
   * @return zero in case of success, non-zero on error.
   *
   */
  virtual int parse_and_enqueue(StreamConnection& connection,
    const std::shared_ptr<const Buffer>&, const RpcReader& reader, const Id&,
    MessageFrame::Type message_type = MessageFrame::Type::rpc)
    = 0;
  /* Dispatch parsed message(s) */
  virtual int dispatch(StreamConnection&) = 0;
};

class RpcDispatch;

class UriParser : public Parser {
public:
  UriParser(const std::map<std::string, IoService::rest_handler_type>& rest,
    std::optional<std::string> cluster_name);
  int parse_and_enqueue(StreamConnection& connection,
    const std::shared_ptr<const Buffer>&, const RpcReader& reader,
    const Id&, MessageFrame::Type message_type = MessageFrame::Type::rpc) override;
  int dispatch(StreamConnection&) override;

private:
  int dispatch(StreamConnection&, const craft::rest::uri&);
  const std::map<std::string, IoService::rest_handler_type>& rest_;
  std::optional<std::string> cluster_name_;
};

class RpcParser : public Parser {
public:
  /**
   * @param connection Connection associated to the parser.
   * @param dispatch RPC dispatch object for delivering RPC messages.
   */
  RpcParser(RpcDispatch& dispatch);
  int parse_and_enqueue(StreamConnection& connection,
    const std::shared_ptr<const Buffer>&, const RpcReader& reader,
    const Id& target,
    MessageFrame::Type message_type = MessageFrame::Type::rpc) override;
  int dispatch(StreamConnection& connection) override;

private:
  RpcDispatch& rpc_dispatch_;
};
} // namespace craft

#endif // CRAFT_WIRE_PROTOCOL_HPP
