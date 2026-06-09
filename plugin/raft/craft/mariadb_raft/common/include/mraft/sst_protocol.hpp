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

#ifndef MRAFT_REPLICATION_SST_H
#define MRAFT_REPLICATION_SST_H

#include "craft/cluster_io_service.hpp"
#include "craft/rest_handshake.hpp"

namespace mraft {

enum class SstStage
{
  /** Client is requesting the SST. */
  requesting,
  /** The donor is becoming a donor. */
  becoming_donor,
  /** The donor is donating SST. */
  donating,
  /** The SST is complete. */
  complete,
  /** The donor declined to serve SST. */
  declined,
  /** SST donation failed. */
  failed,
  /** Reserved. */
  unknown
};

std::ostream &operator<<(std::ostream &os, SstStage stage);

/**
 * Handle class for SST requests.
 */
class SstRequestHandle : public std::enable_shared_from_this<SstRequestHandle>
{
public:
  /**
   * Construct a SST request handle.
   *
   * @param connection_handle
   * @param method SST method
   * @param receive_address Address to receive SST data
   * @param negotiated_caps Negotiated capabilities
   */
  SstRequestHandle(
      const std::shared_ptr<craft::IoService::connection_handle> &,
      const std::string &method,
      const std::string& receive_address,
      craft::Capabilities negotiated_caps);

  std::string params() const;
  /**
   * Signal the client of becoming a donor.
   */
  void stage_becoming_donor();

  /**
   * Signal the client that the SST donation has started.
   */
  void stage_donating();

  /**
   * Signal the client that the SST is complete.
   *
   * @param message Diagnostic text relayed to the joiner.
   */
  void complete(const std::string& message);

  /**
   * Decline from SST donation before any state was transferred.
   *
   * @param reason Reason string relayed to the joiner.
   */
  void decline(const std::string& reason);

  /**
   * Signal the client that SST donation was attempted but failed
   * mid-flight. Use decline() instead if the donation never started.
   *
   * @param reason Reason string relayed to the joiner.
   */
  void fail(const std::string& reason);


  const std::string& method() const { return m_method; }
  const std::string& receive_address() const { return m_receive_address; }
private:
  void report_stage(SstStage stage, const std::string &status);
  void wait_client_close();
  std::shared_ptr<craft::IoService::connection_handle> m_connection;
  std::string m_method;
  std::string m_receive_address;
  craft::Streambuf m_read_buf{};
  craft::Capabilities m_negotiated_caps;
};

class SstServer
{
public:
  static const std::string sst_params;
  using SstRequestHandlerType=
      std::function<void(const std::shared_ptr<SstRequestHandle> &)>;
  /**
     Construct a SST server.

     @param io_service Reference to IO service.
     @param request_handler Request handler function object.
   */
  SstServer(craft::IoService &io_service,
                 SstRequestHandlerType request_handler);
  /**
     Destructor.
   */
  ~SstServer();

private:
  void
  handle_request(const std::shared_ptr<craft::IoService::connection_handle>
                     &connection_handle,
                 const std::string &query);
  craft::IoService &m_io_service;
  SstRequestHandlerType m_handler;
};

class SstClient : public std::enable_shared_from_this<SstClient>
{
public:
  using notification_handler_type= std::function<void(
    const craft::error_code &, SstStage, const std::string &)>;
  SstClient(craft::IoService &ios, notification_handler_type handler);
  void request(const craft::Address &address, const std::string& method,
               const std::string& receive_address);
  void close();
private:
  void notify_failed(const craft::error_code &ec, SstStage stage,
                     const std::string &msg);
  void handle_connect(const craft::error_code &ec);
  void send_request();
  void receive_result();
  void handle_result();
  craft::IoService &m_ios;
  notification_handler_type m_handler;
  std::shared_ptr<craft::IoService::connection_handle> m_connection;
  craft::Streambuf m_read_buf;

  // Parameters which are sent to server
  std::string m_method;
  std::string m_receive_address;
};

} // namespace mraft
#endif /* MRAFT_REPLICATION_SST_H */