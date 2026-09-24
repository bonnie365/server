/* Copyright 2024-2025 Codership Oy <info@codership.com>

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301  USA */

/*
  Implementation of wsrep connection monitor service.
*/

#ifndef WSREP_PROVIDER_CONNECTION_MONITOR_H
#define WSREP_PROVIDER_CONNECTION_MONITOR_H

#include "wsrep/connection_monitor_service.hpp"
#include <string>
#include <map>
#include <cstdint>

wsrep::connection_monitor_service* wsrep_connection_monitor_service_init();

void wsrep_connection_monitor_service_deinit();

bool wsrep_connection_monitor_connect(wsrep_connection_key_t id,
                                      const std::string &scheme,
                                      const std::string &local_addr,
                                      const std::string &remote_addr);

bool wsrep_connection_monitor_disconnect(wsrep_connection_key_t id);

bool wsrep_connection_monitor_ssl_info(wsrep_connection_key_t id,
                                       const std::string &cipher,
                                       const std::string &certificate_subject,
                                       const std::string &certificate_issuer,
                                       const std::string &version);

/** Record the raft TLS details that wsrep_connection_monitor_ssl_info()
  has no field for. The service interface is shared with Galera, so the
  raft provider calls this directly. A Galera connection leaves these
  values empty.

  @param id          Connection key, as used by the other calls
  @param tls_mode    Mode in force: "disabled", "encrypt" or "verify_ca"
  @param verify      Peer certificate verification result: "OK" or the
                     X509 error. Empty if the mode does not verify.
  @param not_before  Start of the peer certificate validity period
  @param not_after   End of the peer certificate validity period
*/
bool wsrep_connection_monitor_raft_tls_details(
    wsrep_connection_key_t id,
    const std::string &tls_mode,
    const std::string &verify,
    const std::string &not_before,
    const std::string &not_after);

/** Structure holding information of one Galera or raft connection */
typedef struct
{
  uintptr_t connection_id;
  std::string scheme;
  std::string local_address;
  std::string remote_address;
  std::string cipher;
  std::string certificate_subject;
  std::string certificate_issuer;
  std::string version;
  std::string tls_mode;
  std::string certificate_verification;
  std::string certificate_not_before;
  std::string certificate_not_after;
} wsrep_connection_t;

#endif /* WSREP_PROVIDER_CONNECTION_MONITOR_H */
