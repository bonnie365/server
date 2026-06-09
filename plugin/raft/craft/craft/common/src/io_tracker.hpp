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

/** @file io_tracker.hpp
 *
 * This file contains the definition of the IoTracker class.
 * The IoTracker is used to track the I/O operations, including
 * connections, timers and incoming and outgoing messages.
 */

#pragma once

#ifndef CRAFT_IO_TRACKER_HPP
#define CRAFT_IO_TRACKER_HPP

#include "craft/io_service_handler.hpp"
#include "craft/ptree.hpp"

#include <boost/circular_buffer.hpp>

#include <chrono>
namespace craft {
class Rpc;
class TcpConnection;

class IoTracker {
public:
  IoTracker();
  ~IoTracker();

  // Non-copyable
  IoTracker(const IoTracker&) = delete;
  IoTracker& operator=(const IoTracker&) = delete;

  /** Record an RPC message. */
  void record_rpc(const std::shared_ptr<const craft::Rpc>& rpc);

  /** Record a connection.
   *
   * @param connection The connection to record.
   * @param state The state of the connection.
   */
  void record_connection(const craft::TcpConnection& connection,
    const std::string& state, const ServiceList& services = {});

  /** Return the state of the IoTracker as a Ptree. */
  craft::Ptree as_ptree() const;

private:
  struct ConnectionEntry {
    std::string state;
    std::string local_endpoint;
    std::string remote_endpoint;
    ServiceList services;
    std::chrono::system_clock::time_point timestamp;
  };
  boost::circular_buffer<ConnectionEntry> connection_history_ { 100 };
  struct RpcEntry {
    std::shared_ptr<const craft::Rpc> rpc;
    std::chrono::system_clock::time_point timestamp;
  };
  boost::circular_buffer<RpcEntry> rpc_history_ { 100 };

  /** PTree helpers */
  static void add_connection_entry(
    Ptree& history, const ConnectionEntry& entry);
  static void add_rpc_entry(Ptree& history, const RpcEntry& entry);
};

} // namespace craft

#endif // CRAFT_IO_TRACKER_HPP
