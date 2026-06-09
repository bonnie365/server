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

#include "io_tracker.hpp"

#include "craft/capnp_helpers.hpp"
#include "craft/clock.hpp"
#include "craft/ptree.hpp"
#include "craft/rpc.hpp"
#include "protocol.capnp.h"
#include "tcp_connection.hpp"

#include <boost/variant.hpp>
#include <sstream>

craft::IoTracker::IoTracker() = default;

craft::IoTracker::~IoTracker() = default;

void craft::IoTracker::record_rpc(const std::shared_ptr<const craft::Rpc>& rpc)
{
  rpc_history_.push_back(RpcEntry { rpc, std::chrono::system_clock::now() });
}

void craft::IoTracker::record_connection(const craft::TcpConnection& connection,
  const std::string& state, const ServiceList& services)
{
  connection_history_.push_back(
    ConnectionEntry { state, connection.local_address().to_string(),
      connection.remote_address().to_string(), services,
      std::chrono::system_clock::now() });
}

void craft::IoTracker::add_connection_entry(
  Ptree& history, const ConnectionEntry& entry)
{
  Ptree connection_ptree;
  connection_ptree.put("state", entry.state);
  connection_ptree.put("local_endpoint", entry.local_endpoint);
  connection_ptree.put("remote_endpoint", entry.remote_endpoint);
  Ptree services_ptree;
  for (const auto& service : entry.services) {
    Ptree service_entry;
    service_entry.put("id", service.id().to_string());
    service_entry.put("type", service.type());
    service_entry.put("address", service.address());
    services_ptree.push_back(std::make_pair("", service_entry));
  }
  connection_ptree.add_child("services_list", services_ptree);
  connection_ptree.put("timestamp", format_timestamp(entry.timestamp));
  history.push_back(std::make_pair("connection", connection_ptree));
}

void craft::IoTracker::add_rpc_entry(Ptree& history, const RpcEntry& entry)
{
  std::ostringstream oss;
  entry.rpc->print(oss);
  /* Try to get a bit cleaner output by reading capnp procuced json
   * back. If it fails, add as a string. */
  Ptree rpc_ptree;
  try {
    std::istringstream iss { oss.str() };
    read_json(iss, rpc_ptree);
  } catch (...) {
    rpc_ptree.clear();
    rpc_ptree.put("", oss.str());
  }
  rpc_ptree.put("timestamp", format_timestamp(entry.timestamp));
  history.push_back(std::make_pair("message", rpc_ptree));
}

craft::Ptree craft::IoTracker::as_ptree() const
{
  Ptree history;

  // Create a sorted map of entries
  std::map<std::chrono::system_clock::time_point,
    boost::variant<ConnectionEntry, RpcEntry>>
    entries;
  for (const auto& conn : connection_history_) {
    entries.insert(std::make_pair(conn.timestamp, conn));
  }
  for (const auto& rpc : rpc_history_) {
    entries.insert(std::make_pair(rpc.timestamp, rpc));
  }

  struct EntryVisitor : boost::static_visitor<void> {
    Ptree& history;
    void operator()(const ConnectionEntry& entry) const
    {
      IoTracker::add_connection_entry(history, entry);
    }
    void operator()(const RpcEntry& entry) const
    {
      IoTracker::add_rpc_entry(history, entry);
    }
    EntryVisitor(Ptree& a_history)
      : history(a_history)
    {
    }
  };

  std::for_each(
    entries.begin(), entries.end(), [this, &history](const auto& entry) {
      EntryVisitor visitor { history };
      boost::apply_visitor(visitor, entry.second);
    });
  Ptree state;
  state.add_child("history", history);
  return state;
}