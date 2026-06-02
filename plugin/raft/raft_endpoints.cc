/* Copyright (c) 2026 MariaDB Corporation.

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "raft_endpoints.h"

#include <string>
#include <utility>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>

#include "craft/cluster_io_service.hpp"
#include "craft/exception.hpp"

namespace {

/* Resolve host+port to a craft::Address; a numeric IP directly, a name via
   io_service. */
craft::Address resolve_address(craft::ClusterIoService &io_service,
                               const std::string &host, unsigned short port)
{
  try
  {
    return craft::Address{host, port};
  }
  catch (const craft::InvalidArgument &)
  {
    craft::Address ret{};
    io_service.async_resolve(host, port,
        [&ret](const auto &, auto addrs)
        {
          if (!addrs.empty())
            ret= addrs[0];
        });
    io_service.run_one();
    return ret;
  }
}

/*
  Split "host[:port]". If a port is present it is returned; otherwise the whole
  string is the host and default_port is used.
*/
std::pair<std::string, unsigned short> split_host_port(
    const std::string &str, unsigned short default_port)
{
  try
  {
    return craft::split_address_and_port(str);
  }
  catch (const craft::InvalidArgument &)
  {
    return {str, default_port};
  }
}

/* Return true if str contains a port part (host:port). */
bool has_port(const std::string &str)
{
  try
  {
    craft::split_address_and_port(str);
    return true;
  }
  catch (const craft::InvalidArgument &)
  {
    return false;
  }
}

} // namespace

Raft_endpoints Raft_endpoints::from_config(craft::ClusterIoService &io_service,
                                           const char *node_address,
                                           const char *bind_address,
                                           unsigned short server_port,
                                           unsigned short sst_port)
{
  Raft_endpoints ep;

  /* Advertised from node_address; a port there sets the server port (shared
     with bind, below). SST always uses sst_port. */
  auto [adv_host, eff_server_port]=
      split_host_port(node_address ? node_address : "", server_port);
  const craft::Address advertised=
      resolve_address(io_service, adv_host, eff_server_port);
  ep.advertised_server= advertised;
  ep.advertised_sst= craft::Address{advertised.ip(), sst_port};

  /* Bind from raft-bind-address; unset -> wildcard (listen on all interfaces,
     OS-route outgoing). */
  if (!bind_address || bind_address[0] == '\0')
  {
    const boost::asio::ip::address wildcard=
        advertised.ip().is_v6()
            ? boost::asio::ip::address{boost::asio::ip::address_v6{}}
            : boost::asio::ip::address{boost::asio::ip::address_v4{}};
    ep.bind_server= craft::Address{wildcard, eff_server_port};
    ep.bind_sst= craft::Address{wildcard, sst_port};
  }
  else
  {
    if (has_port(bind_address))
      throw craft::InvalidArgument(
          std::string("raft-bind-address must be a bare IP without a port: ")
          + bind_address);

    /* The craft::Address ctor throws InvalidArgument for a non-numeric value,
       rejecting host names. */
    const craft::Address bind{std::string(bind_address), eff_server_port};
    ep.bind_server= bind;
    ep.bind_sst= craft::Address{bind.ip(), sst_port};
  }

  return ep;
}

void Raft_endpoints::validate_bind_address(const char *bind_address)
{
  /* Empty/null -> wildcard bind, always valid. */
  if (!bind_address || bind_address[0] == '\0')
    return;

  /* A bind address must be a bare IP with no port. */
  if (has_port(bind_address))
    throw craft::InvalidArgument(
        std::string("raft-bind-address must be a bare IP without a port: ")
        + bind_address);

  /* Must be a numeric IP: the craft::Address ctor is numeric-only and throws
     for a host name. */
  const craft::Address addr{std::string(bind_address), 0};

  /* Must be a local interface: verify with an ephemeral-port test bind so a
     non-local address is rejected up front, not later at bind time. */
  boost::asio::io_context ioc;
  boost::asio::ip::tcp::acceptor acceptor{ioc};
  boost::system::error_code ec;
  const boost::asio::ip::tcp::endpoint endpoint{addr.ip(), 0};
  acceptor.open(endpoint.protocol(), ec);
  if (!ec)
    acceptor.bind(endpoint, ec);
  if (ec)
    throw craft::InvalidArgument(
        std::string("raft-bind-address is not a local interface address: ")
        + bind_address + " (" + ec.message() + ")");
}

std::optional<craft::Address> Raft_endpoints::source_bind(
    const char *bind_address)
{
  validate_bind_address(bind_address);
  /* Unset -> wildcard -> no explicit source (the OS routes by destination). */
  if (!bind_address || bind_address[0] == '\0')
    return std::nullopt;
  /* Numeric IP with an ephemeral source port. */
  return craft::Address{std::string(bind_address), 0};
}
