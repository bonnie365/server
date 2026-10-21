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

#include "craft/cluster_io_service.hpp"

#include "async_stream_socket.hpp"

#include "craft/client_rpc.hpp"
#include "craft/filesystem.hpp"
#include "craft/tcp_stream.hpp"
#include "wire_protocol.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/test/unit_test.hpp>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>




struct local_fixture {
  /* Disable connection timeouts */
  craft::ClusterIoServiceParams io_params{0.};
  craft::TcpStreamFactory stream_factory{};
  craft::RpcReader reader;
  craft::ClusterIoService io_service;
  craft::Id id;
  craft::IncarnationId incarnation;
  local_fixture()
    : io_service {stream_factory, reader, io_params}
    , id { "client" }
    , incarnation(1)
  {
    io_service.register_target(id, "client");
    // Consumes internal post event to call connection handlers
    io_service.run_one();
  }
};

BOOST_FIXTURE_TEST_CASE(cluster_io_service_local_rpc_test, local_fixture)
{
  craft::RpcSeqno count { 0 };
  auto handler_fn = [&count](const std::shared_ptr<const craft::Rpc>& rpc) {
    BOOST_REQUIRE(rpc->rpc_id().seqno() == count);
    ++count;
  };
  io_service.register_handler(
    id, craft::Rpc::client_request_result, handler_fn);
  auto rpc = std::make_shared<craft::ClientRequestResult>(id,
    craft::RpcId { id, 0 }, incarnation, craft::ClientRequestResult::success);
  io_service.send(rpc, id);
  BOOST_REQUIRE(count == 0);
  io_service.run_one();
  BOOST_REQUIRE(count == 1);
}

BOOST_FIXTURE_TEST_CASE(cluster_io_service_local_two_rpc_test, local_fixture)
{
  craft::RpcSeqno count { 0 };
  auto handler_fn = [&count](const std::shared_ptr<const craft::Rpc>& rpc) {
    BOOST_REQUIRE(rpc->rpc_id().seqno() == count);
    ++count;
  };
  io_service.register_handler(
    id, craft::Rpc::client_request_result, handler_fn);
  auto rpc = std::make_shared<craft::ClientRequestResult>(id,
    craft::RpcId { id, 0 }, incarnation, craft::ClientRequestResult::success);
  io_service.send(rpc, id);
  BOOST_REQUIRE(count == 0);
  rpc = std::make_shared<craft::ClientRequestResult>(id, craft::RpcId { id, 1 },
    incarnation, craft::ClientRequestResult::success);
  io_service.send(rpc, id);
  BOOST_REQUIRE(count == 0);
  io_service.run_one();
  BOOST_REQUIRE(count == 2);
}

BOOST_FIXTURE_TEST_CASE(cluster_io_service_local_rpc_batch_test, local_fixture)
{
  craft::RpcSeqno count { 0 };
  auto handler_fn = [&count](const std::shared_ptr<const craft::Rpc>& rpc) {
    BOOST_REQUIRE(rpc->rpc_id().seqno() == count);
    ++count;
  };
  io_service.register_handler(
    id, craft::Rpc::client_request_result, handler_fn);

  io_service.send(
    std::make_shared<craft::ClientRequestResult>(id, craft::RpcId { id, 0 },
      incarnation, craft::ClientRequestResult::success),
    id);
  io_service.send(
    std::make_shared<craft::ClientRequestResult>(id, craft::RpcId { id, 1 },
      incarnation, craft::ClientRequestResult::success),
    id);

  BOOST_REQUIRE(count == 0);
  io_service.run_one();
  BOOST_REQUIRE(count == 2);
}

BOOST_FIXTURE_TEST_CASE(cluster_io_service_local_async_resolve, local_fixture)
{
  const unsigned short port = 10000;
  io_service.async_resolve("localhost", port,
    [&](const auto& ec, std::vector<craft::Address> results) {
      BOOST_REQUIRE(! ec);
      BOOST_REQUIRE(! results.empty());
      BOOST_REQUIRE(results[0].ip().is_loopback());
      BOOST_REQUIRE_EQUAL(results[0].port(), port);
    });
  io_service.run_one();
}

struct connection_handler : public craft::IoServiceConnectionHandler {
  void on_event(const std::string& event) override
  {
    craft::log_info() << "unittest: " << event;
    if (expect_on_event)
      expect_on_event(event);
  }

  void on_connect(const craft::ServiceList& services) override
  {
    craft::log_info() << "unittest on_connect: " << services;
    if (expect_on_connect)
      expect_on_connect(services);
  }

  void on_disconnect(const craft::ServiceList& services) override
  {
    craft::log_info() << "unittest on_disconnect: " << services;
    if (expect_on_disconnect)
      expect_on_disconnect(services);
  }
  std::function<void(const std::string&)> expect_on_event {};
  std::function<void(const craft::ServiceList&)> expect_on_connect {};
  std::function<void(const craft::ServiceList&)> expect_on_disconnect {};
};

struct two_services_fixture {
  craft::Id client_id;
  craft::IncarnationId incarnation;
  craft::StateId state_id;
  craft::Index session_token;
  craft::Id server_id;
  craft::TcpStreamFactory stream_factory{};
  /* Tests using this fixture may test for connection timeout expiration.
   * Have nonzero timeout, but keep it relatively short to keep the
   * test runtime relatively short. */
  craft::ClusterIoServiceParams io_params { 3. };
  craft::RpcReader reader;
  craft::ClusterIoService client_io_service;
  craft::ClusterIoService server_io_service;
  std::shared_ptr<connection_handler> client_connection_handler;
  std::shared_ptr<connection_handler> server_connection_handler;

  bool client_call_handler_called { false };
  craft::IoServiceHandler::rpc_handler_func client_call_handler{};
  bool client_result_handler_called { false };
  craft::IoServiceHandler::rpc_handler_func client_result_handler{};
  two_services_fixture()
    : client_id("client")
    , incarnation(1)
    , state_id { "10000000-0000-0000-0000-000000000000" }
    , session_token(1)
    , server_id("server")
    , client_io_service { stream_factory, reader, io_params,
      craft::ClusterIoService::allow_filter, "client" }
    , server_io_service { stream_factory, reader, io_params,
      craft::ClusterIoService::allow_filter, "server" }
    , client_connection_handler { std::make_shared<connection_handler>() }
    , server_connection_handler { std::make_shared<connection_handler>() }
  {
    client_io_service.listen({ "127.0.0.1", 0 });
    server_io_service.listen({ "127.0.0.1", 0 });
    client_io_service.register_target(client_id, "client");
    server_io_service.register_target(server_id, "server");
    // Handlers need to be registered before connections are established
    // to get them propagated in early keepalive messages.
    client_call_handler = [this](
      const std::shared_ptr<const craft::Rpc>&) -> void { client_call_handler_called = true; };
    server_io_service.register_handler(
      server_id, craft::Rpc::register_client_call, client_call_handler);
    client_result_handler = [this](
      const std::shared_ptr<const craft::Rpc>&) -> void { client_result_handler_called = true; };
    client_io_service.register_handler(
      client_id, craft::Rpc::register_client_result, client_result_handler);

    client_io_service.register_handler(client_connection_handler);
    server_io_service.register_handler(server_connection_handler);

    bool called { false };
    client_connection_handler->expect_on_connect
      = [&called](const craft::ServiceList& services) {
          BOOST_REQUIRE(! services.empty());
          BOOST_REQUIRE(services.begin()->type() == "client");
          called = true;
        };
    craft::log_info() << "Services notification client";
    client_io_service.run_one();
    BOOST_REQUIRE(called);
    client_connection_handler->expect_on_connect = nullptr;
    called = false;

    server_connection_handler->expect_on_connect
      = [&called](const craft::ServiceList& services) {
          BOOST_REQUIRE(! services.empty());
          BOOST_REQUIRE(services.begin()->type() == "server");
          called = true;
        };
    craft::log_info() << "Services notification server";
    server_io_service.run_one();
    BOOST_REQUIRE(called);
    server_connection_handler->expect_on_connect = nullptr;
    called = false;

    craft::log_info() << "Client connect()";
    client_io_service.cluster_connect(
      server_id, server_io_service.listen_address());

    server_connection_handler->expect_on_event
      = [&called](const std::string& event) {
          craft::log_info() << "Expect on event:" << event;
          BOOST_REQUIRE(event.find("accepted") != std::string::npos);
          called = true;
        };
    craft::log_info() << "Server accept()";
    server_io_service.run_one();
    BOOST_REQUIRE(called);
    called = false;
    client_connection_handler->expect_on_event
      = [&called](const std::string& event) {
          craft::log_info() << "Expect on event: " << event;
          BOOST_REQUIRE(event.find("connected") != std::string::npos);
          called = true;
        };
    // Client gets Connected notification
    client_io_service.run_one();
    BOOST_REQUIRE(called);
    called = false;
    craft::log_info() << "Client send hanshake";
    client_io_service.run_one();
    // Server handles handshake and sends handshake response and first
    // keepalive
    craft::log_info() << "Server wait accepted";
    server_io_service.run_one();
    craft::log_info() << "Server handle handshake";
    server_io_service.run_one();
    craft::log_info() << "Server send handshake response";
    server_io_service.run_one();
    craft::log_info() << "Server send keepalive";
    server_io_service.run_one();
    client_connection_handler->expect_on_connect
      = [&called](const craft::ServiceList& services) {
          BOOST_REQUIRE(services.size() == 1);
          BOOST_REQUIRE(services.begin()->id() == craft::Id("server"));
          BOOST_REQUIRE(! services.begin()->address().empty());
          called = true;
        };
    craft::log_info() << "Client expect handshake response";
    client_io_service.run_one();
    craft::log_info() << "Client handle keepalive write";
    client_io_service.run_one();
    craft::log_info() << "Client expect keepalive with services";

    BOOST_REQUIRE(called);
    client_connection_handler->expect_on_connect = nullptr;
    called = false;
    // On receiving handshake response, client sends a keepalive
    // back to server containing its own services list.
    server_connection_handler->expect_on_connect
      = [&called](const craft::ServiceList& services) {
          BOOST_REQUIRE(services.size() == 1);
          BOOST_REQUIRE(services.begin()->id() == craft::Id("client"));
          BOOST_REQUIRE(! services.begin()->address().empty());
          called = true;
        };
    // The keepalive write completes synchronously, so its completion handler
    // is dispatched separately from the write; drive the server until the
    // client's services are delivered.
    while (! called) {
      server_io_service.run_one();
    }
    server_connection_handler->expect_on_connect = nullptr;
  }

  ~two_services_fixture()
  {
    /* Reset connection handler functions before cluster_io_service
     * destructor is run. The destructor may call these functions
     * if there are still open connections, and tests may use references
     * to stack allocated variables in these functions. */
    BOOST_TEST_MESSAGE("Resetting connection handlers");
    client_connection_handler->expect_on_event = nullptr;
    client_connection_handler->expect_on_connect = nullptr;
    client_connection_handler->expect_on_disconnect = nullptr;
    server_connection_handler->expect_on_event = nullptr;
    server_connection_handler->expect_on_connect = nullptr;
    server_connection_handler->expect_on_disconnect = nullptr;
    std::ostringstream client_oss;
    craft::write_json(client_oss, client_io_service.as_ptree(), false);
    BOOST_TEST_MESSAGE("Client Ptree: " << client_oss.str());
    std::ostringstream server_oss;
    craft::write_json(server_oss, server_io_service.as_ptree(), false);
    BOOST_TEST_MESSAGE("Server Ptree: " << server_oss.str());
  }
};

BOOST_FIXTURE_TEST_CASE(cluster_io_service_connect_test, two_services_fixture)
{
  // The main test body is two_services_fixture constructor
}

/* Regression test for the established/no-services lifecycle gap.
 *
 * On the client side TcpConnection used to call remove_from_pending() inside
 * become_established(), removing the connection from pending_connections_
 * while it was not yet present in connections_ (which only happens once the
 * peer's first keepalive triggers update_services()). A cluster_connect()
 * call landing in that window — exercised in production by the plugin's
 * apply_event(cc) path that calls update_cluster_addresses repeatedly —
 * was not deduplicated and produced a duplicate outgoing connection.
 *
 * Drive the full handshake sequence and call cluster_connect() at every
 * step. With the fix the connection stays in pending_connections_ until
 * update_services() inserts it into connections_, so the dedup never gaps. */
BOOST_AUTO_TEST_CASE(cluster_io_service_no_dup_during_lifecycle_gap_test)
{
  craft::ClusterIoServiceParams io_params { 0. };
  craft::TcpStreamFactory stream_factory {};
  craft::RpcReader reader;
  craft::ClusterIoService client_io_service { stream_factory, reader, io_params,
    craft::ClusterIoService::allow_filter, "client" };
  craft::ClusterIoService server_io_service { stream_factory, reader, io_params,
    craft::ClusterIoService::allow_filter, "server" };
  client_io_service.listen({ "127.0.0.1", 0 });
  server_io_service.listen({ "127.0.0.1", 0 });
  client_io_service.register_target(craft::Id { "client" }, "client");
  server_io_service.register_target(craft::Id { "server" }, "server");

  /* Drain the initial register_local_peer post on each side. */
  client_io_service.run_one();
  server_io_service.run_one();

  const auto server_addr = server_io_service.listen_address();
  client_io_service.cluster_connect(craft::Id { "server" }, server_addr);

  bool client_on_connect_seen { false };
  auto client_handler = std::make_shared<connection_handler>();
  client_handler->expect_on_connect
    = [&client_on_connect_seen](const craft::ServiceList& services) {
        if (! services.empty()
          && services.begin()->id() == craft::Id("server")) {
          client_on_connect_seen = true;
        }
      };
  client_io_service.register_handler(client_handler);

  /* Drive both io services and call cluster_connect at every step so that
   * at least one call lands in each lifecycle phase including the
   * established-without-services window. */
  for (int i = 0; i < 50 && ! client_on_connect_seen; ++i) {
    client_io_service.cluster_connect(craft::Id { "server" }, server_addr);
    server_io_service.run_one();
    client_io_service.cluster_connect(craft::Id { "server" }, server_addr);
    client_io_service.run_one();
  }
  BOOST_REQUIRE(client_on_connect_seen);

  /* Count outgoing connections (pending + established) in client's ptree. */
  const auto state = client_io_service.as_ptree();
  int outgoing { 0 };
  for (const auto& section :
    { std::string { "pending_connections" },
      std::string { "established_connections" } }) {
    if (const auto child = state.get_child_optional(section)) {
      for (const auto& entry : *child) {
        if (entry.second.get<std::string>("direction", {}) == "outgoing") {
          ++outgoing;
        }
      }
    }
  }
  BOOST_REQUIRE_EQUAL(outgoing, 1);

  client_handler->expect_on_connect = nullptr;
}

BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_send_client_test, two_services_fixture)
{
  client_call_handler_called = false;
  client_io_service.send(
    std::make_shared<craft::RegisterClientCall>(client_id, state_id,
      incarnation,
      craft::ClientInfo { client_id, incarnation, state_id, session_token,
        std::chrono::seconds(15), craft::Buffer {},
        craft::ClientInfo::Capabilities::none }),

    server_id);
  // Completes post
  client_io_service.run_one();
  // Completes send
  client_io_service.run_one();
  // Completes receive
  server_io_service.run_one();
  BOOST_REQUIRE(client_call_handler_called);
}

BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_send_server_test, two_services_fixture)
{
  client_result_handler_called = false;
  server_io_service.send(
    std::make_shared<craft::RegisterClientResult>(
      server_id, craft::RpcId { client_id, 0 }, incarnation, 3,
      craft::RegisterClientResult::success),
    client_id);
  // Completes post; the write itself completes synchronously so the data is
  // on the wire after this.
  server_io_service.run_one();
  // Drain the client until the result is received.
  while (! client_result_handler_called) {
    client_io_service.run_one();
  }
}

// Verify that on_connect and on_disconnect callbacks are not called
// if keepalive message didn't introduce any changes in services.
BOOST_FIXTURE_TEST_CASE(cluster_io_service_keepalive_test, two_services_fixture)
{
  bool client_on_connect_called { false };
  bool client_on_disconnect_called { false };
  bool server_on_connect_called { false };
  bool server_on_disconnect_called { false };
  client_connection_handler->expect_on_connect
    = [&client_on_connect_called](
        const craft::ServiceList&) { client_on_connect_called = true; };
  client_connection_handler->expect_on_disconnect
    = [&client_on_disconnect_called](
        const craft::ServiceList&) { client_on_disconnect_called = true; };
  server_connection_handler->expect_on_connect
    = [&server_on_connect_called](
        const craft::ServiceList&) { server_on_connect_called = true; };
  server_connection_handler->expect_on_disconnect
    = [&server_on_disconnect_called](
        const craft::ServiceList&) { server_on_disconnect_called = true; };
  client_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  client_io_service.run_one();
  BOOST_REQUIRE(! client_on_connect_called);
  BOOST_REQUIRE(! client_on_disconnect_called);
  BOOST_REQUIRE(! server_on_connect_called);
  BOOST_REQUIRE(! server_on_disconnect_called);
}

// Verify that adding a new service propagates
BOOST_FIXTURE_TEST_CASE(cluster_io_service_add_service, two_services_fixture)
{
  client_io_service.register_target(craft::Id("admin"), "admin");
  // Sends keepalive
  bool client_on_connect_called { false };
  client_connection_handler->expect_on_connect
    = [&client_on_connect_called](const craft::ServiceList& services) {
        BOOST_REQUIRE(! services.empty());
        BOOST_REQUIRE(services.begin()->id() == craft::Id("admin"));
        BOOST_REQUIRE(services.begin()->type() == "admin");
        client_on_connect_called = true;
      };
  // Drain the client until the local connection handler is notified of the
  // new service, then flush the keepalive to the server.
  while (! client_on_connect_called) {
    client_io_service.run_one();
  }
  client_io_service.run_one();

  bool server_on_connect_called { false };
  server_connection_handler->expect_on_connect
    = [&server_on_connect_called](const craft::ServiceList& services) {
        BOOST_REQUIRE(! services.empty());
        BOOST_REQUIRE(services.begin()->id() == craft::Id("admin"));
        BOOST_REQUIRE(services.begin()->type() == "admin");
        server_on_connect_called = true;
      };
  while (! server_on_connect_called) {
    server_io_service.run_one();
  }
}

// Verify that adding a new service propagates even if it has a
// same id as a previosly added service.
BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_add_service_same_id, two_services_fixture)
{
  // Service type "admin", id "client"
  client_io_service.register_target(craft::Id("client"), "admin");
  // Sends keepalive
  bool client_on_connect_called { false };
  client_connection_handler->expect_on_connect
    = [&client_on_connect_called](const craft::ServiceList& services) {
        BOOST_REQUIRE(! services.empty());
        BOOST_REQUIRE(services.begin()->id() == craft::Id("client"));
        BOOST_REQUIRE(services.begin()->type() == "admin");
        client_on_connect_called = true;
      };
  // Drain the client until the local connection handler is notified of the
  // new service, then flush the keepalive to the server.
  while (! client_on_connect_called) {
    client_io_service.run_one();
  }
  client_io_service.run_one();

  bool server_on_connect_called { false };
  server_connection_handler->expect_on_connect
    = [&server_on_connect_called](const craft::ServiceList& services) {
        BOOST_REQUIRE(! services.empty());
        BOOST_REQUIRE(services.begin()->id() == craft::Id("client"));
        BOOST_REQUIRE(services.begin()->type() == "admin");
        server_on_connect_called = true;
      };
  while (! server_on_connect_called) {
    server_io_service.run_one();
  }
}

// StatusObserver that counts established connections. The fixture
// drives io_service progress until every node observes the expected
// connection count, which is the user-visible signal that the mesh
// has fully connected.
struct mesh_status_observer : public craft::IoService::StatusObserver {
  size_t connected_count { 0 };
  void notify_connected(const Connection&) override { ++connected_count; }
  void notify_disconnected(ConnectionId) override
  {
    if (connected_count > 0) {
      --connected_count;
    }
  }
};

// Four-node fixture spread across two segments (two nodes per
// segment). All nodes are "server"-type so they enter each other's
// SegmentRouter::peers_. Connections are established in a full mesh
// and the fixture only returns once every node's StatusObserver has
// reported N-1 connected peers, after which any pending keepalives
// are drained so segment_id information has propagated to every
// segment router.
struct mesh_segmentation_fixture {
  static constexpr size_t num_nodes = 4;
  static constexpr size_t nodes_per_segment = 2;

  craft::TcpStreamFactory stream_factory{};
  craft::RpcReader reader;
  std::vector<std::unique_ptr<craft::ClusterIoService>> services;
  std::vector<craft::Id> ids;
  std::vector<std::unique_ptr<mesh_status_observer>> observers;
  std::vector<std::shared_ptr<connection_handler>> handlers;
  std::vector<size_t> received_counts;
  craft::IncarnationId incarnation { 1 };
  craft::StateId state_id { "10000000-0000-0000-0000-000000000000" };

  mesh_segmentation_fixture()
  {
    received_counts.assign(num_nodes, 0);
    for (size_t i = 0; i < num_nodes; ++i) {
      auto name = "node" + std::to_string(i);
      ids.emplace_back(name);
      craft::ClusterIoServiceParams params { 3. };
      params.segment_id
        = craft::SegmentId("seg-" + std::to_string(i / nodes_per_segment));
      services.push_back(std::make_unique<craft::ClusterIoService>(
        stream_factory, reader, params,
        craft::ClusterIoService::allow_filter, name));
      services.back()->listen({ "127.0.0.1", 0 });
      services.back()->register_target(ids.back(), "server");

      observers.push_back(std::make_unique<mesh_status_observer>());
      services.back()->register_status_observer(observers.back().get());

      handlers.push_back(std::make_shared<connection_handler>());
      services.back()->register_handler(handlers.back());

      services.back()->register_handler(ids.back(),
        craft::Rpc::client_request_call,
        [this, i](const std::shared_ptr<const craft::Rpc>&) {
          ++received_counts[i];
        });
    }

    // Drain the initial local-target on_connect notifications so they
    // don't show up in the connection counts.
    drive_to_quiescence();

    // Connect a full mesh.
    for (size_t i = 0; i < num_nodes; ++i) {
      for (size_t j = i + 1; j < num_nodes; ++j) {
        services[i]->cluster_connect(ids[j], services[j]->listen_address());
      }
    }

    // Drive run_one() across all services until every node has
    // observed (num_nodes - 1) established connections via
    // StatusObserver::notify_connected.
    drive_until(
      [this] {
        for (auto& obs : observers) {
          if (obs->connected_count < num_nodes - 1) {
            return false;
          }
        }
        return true;
      },
      "all peers connected");

    // notify_connected fires when the TCP connection is up; the
    // segment_id field arrives in the first keepalive that follows.
    // Drain pending work so every segment router has the peer's
    // segment_id before the test body runs broadcasts.
    drive_to_quiescence();
  }

  ~mesh_segmentation_fixture()
  {
    for (auto& h : handlers) {
      h->expect_on_event = nullptr;
      h->expect_on_connect = nullptr;
      h->expect_on_disconnect = nullptr;
    }
    for (size_t i = 0; i < observers.size(); ++i) {
      services[i]->deregister_status_observer(observers[i].get());
    }
  }

  // Round-robin poll_one() across every io_service until predicate
  // is true or the system goes quiescent (no service has work).
  // Quiescent-and-still-false is a test failure: it means we are
  // waiting for an event that no longer can occur.
  void drive_until(std::function<bool()> predicate, const char* what,
    size_t max_idle_rounds = 100)
  {
    size_t idle_rounds = 0;
    while (idle_rounds < max_idle_rounds) {
      if (predicate()) {
        return;
      }
      bool any_progress = false;
      for (auto& s : services) {
        while (s->native_handle().poll_one() > 0) {
          any_progress = true;
        }
      }
      if (any_progress) {
        idle_rounds = 0;
      } else {
        ++idle_rounds;
      }
    }
    BOOST_REQUIRE_MESSAGE(predicate(),
      "drive_until: " << what
                      << ": predicate not satisfied before quiescence");
  }

  void drive_to_quiescence(size_t idle_rounds_required = 4)
  {
    size_t idle_rounds = 0;
    while (idle_rounds < idle_rounds_required) {
      bool any_progress = false;
      for (auto& s : services) {
        while (s->native_handle().poll_one() > 0) {
          any_progress = true;
        }
      }
      if (any_progress) {
        idle_rounds = 0;
      } else {
        ++idle_rounds;
      }
    }
  }

  craft::IoService::broadcast_group make_broadcast_group(size_t sender) const
  {
    craft::IoService::broadcast_group group;
    for (size_t i = 0; i < num_nodes; ++i) {
      if (i != sender) {
        group.insert(ids[i]);
      }
    }
    return group;
  }

  std::shared_ptr<const craft::ClientRequestCall> make_call(
    size_t sender, craft::RpcSeqno seqno) const
  {
    return std::make_shared<craft::ClientRequestCall>(ids[sender], state_id,
      craft::RpcId { ids[sender], seqno }, incarnation, craft::Id::nil(),
      craft::RpcSeqno(0), craft::ConstBuffer{}, craft::Index{});
  }
};

// Every node broadcasts a ClientRequestCall to the other three. Verify
// each node receives a broadcast from every other node, exercising
// both the local-segment direct path (within a segment) and the relay
// envelope path (across segments).
BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_segmentation_broadcast, mesh_segmentation_fixture)
{
  for (size_t i = 0; i < num_nodes; ++i) {
    received_counts[i] = 0;
  }

  for (size_t sender = 0; sender < num_nodes; ++sender) {
    services[sender]->broadcast(make_call(sender, craft::RpcSeqno(0)),
      make_broadcast_group(sender));
  }

  drive_until(
    [this] {
      for (size_t i = 0; i < num_nodes; ++i) {
        if (received_counts[i] < num_nodes - 1) {
          return false;
        }
      }
      return true;
    },
    "all nodes received broadcasts from every peer");

  for (size_t i = 0; i < num_nodes; ++i) {
    BOOST_REQUIRE_EQUAL(received_counts[i], num_nodes - 1);
  }
}

struct client_server_fixture {
  /* Disable connection timeouts */
  craft::ClusterIoServiceParams io_params { 0. };
  craft::TcpStreamFactory stream_factory{};
  craft::RpcReader reader;
  craft::ClusterIoService client_io_service;
  craft::ClusterIoService server_io_service;
  std::shared_ptr<craft::IoService::connection_handle> client_connection_handle;
  std::shared_ptr<craft::IoService::connection_handle> server_connection_handle;
  client_server_fixture()
    : client_io_service { stream_factory, reader, io_params,
      craft::ClusterIoService::allow_filter, "client" }
    , server_io_service { stream_factory, reader, io_params,
      craft::ClusterIoService::allow_filter, "server" }
    , client_connection_handle {}
    , server_connection_handle {}
  {
    client_io_service.listen({ "127.0.0.1", 0 });
    server_io_service.listen({ "127.0.0.1", 0 });

    bool handler_called = false;
    client_io_service.async_connect(server_io_service.listen_address(),
      [this, &handler_called](auto result, auto handle) {
        BOOST_REQUIRE(! result);
        BOOST_REQUIRE(handle);
        handler_called = true;
        client_connection_handle = std::move(handle);
      });
    client_io_service.run_one(); // Connect
    server_io_service.run_one(); // Accept
    BOOST_REQUIRE(handler_called);
    BOOST_REQUIRE(client_connection_handle);
  }
};

BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_async_connection_handle, client_server_fixture)
{
  // The test body is in the fixture constructor
}

namespace {
// notify_disconnected() is not noexcept, unlike ClusterIoStream::shutdown(),
// so it is the only way to make ~connection_handle()'s try block throw.
struct ThrowingStatusObserver : public craft::IoService::StatusObserver {
  bool notify_disconnected_called { false };
  void notify_disconnected(ConnectionId) override
  {
    notify_disconnected_called = true;
    throw std::runtime_error("injected notify_disconnected failure");
  }
};
} // namespace

// ~connection_handle() guards stream shutdown and disconnect notification
// with a try/catch in the destructor body (see commit 5caee0d2's history:
// a function-try-block there would rethrow on reaching the end of the
// handler per [except.handle]/15, escaping the noexcept destructor). This
// test drives an observer that actually throws from notify_disconnected(),
// so the guard is exercised for real rather than sitting dead in the suite.
BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_connection_handle_survives_observer_throw,
  client_server_fixture)
{
  ThrowingStatusObserver observer;
  client_io_service.register_status_observer(&observer);

  BOOST_REQUIRE_NO_THROW(client_connection_handle.reset());
  BOOST_REQUIRE(observer.notify_disconnected_called);

  client_io_service.deregister_status_observer(&observer);
}

namespace {
struct MinimalAsyncStreamSocket : craft::AsyncStreamSocket {
  using craft::AsyncStreamSocket::AsyncStreamSocket;
  std::shared_ptr<craft::AsyncStreamSocket> get_shared() override
  {
    return nullptr;
  }
};

struct SharedAsyncStreamSocket
  : craft::AsyncStreamSocket
  , std::enable_shared_from_this<SharedAsyncStreamSocket> {
  using craft::AsyncStreamSocket::AsyncStreamSocket;
  ~SharedAsyncStreamSocket() override { release(); }
  std::shared_ptr<craft::AsyncStreamSocket> get_shared() override
  {
    return shared_from_this();
  }
};
} // namespace

// release() and cancel() must not throw on a socket which was never assigned
// a stream: this is the state a connect failure leaves the handle in, below.
// Testing it here, direct and unguarded, pins the noexcept contract itself -
// going through ~connection_handle() alone would let a reverted release()
// pass unnoticed, since its exception guard silently swallows the exception.
BOOST_AUTO_TEST_CASE(async_stream_socket_release_cancel_unassigned)
{
  boost::asio::io_context ios;
  MinimalAsyncStreamSocket socket { ios };

  BOOST_REQUIRE(!socket.is_open());
  BOOST_REQUIRE_NO_THROW(socket.cancel());

  std::unique_ptr<craft::ClusterIoStream> stream;
  BOOST_REQUIRE_NO_THROW(stream = socket.release());
  BOOST_REQUIRE(!stream);
}

// async_write() of more buffers than one TcpStream::write() takes, with
// one buffer larger than the socket send buffer, calls the handler once
// with the whole sequence transferred.
BOOST_AUTO_TEST_CASE(async_stream_socket_write_buffer_sequence)
{
  int fds[2];
  BOOST_REQUIRE_EQUAL(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  BOOST_REQUIRE_EQUAL(::fcntl(fds[0], F_SETFL, O_NONBLOCK), 0);
  BOOST_REQUIRE_EQUAL(::fcntl(fds[1], F_SETFL, O_NONBLOCK), 0);

  boost::asio::io_context ios;
  auto socket = std::make_shared<SharedAsyncStreamSocket>(ios);
  socket->assign(std::make_unique<craft::TcpStream>(
    craft::ClusterIoStream::NativeHandle(fds[0]), AF_UNIX));
  bool accepted = false;
  socket->wait_accepted([&](const craft::ErrorCode& ec) {
    BOOST_REQUIRE(!ec);
    accepted = true;
  });
  while (!accepted) {
    ios.run_one();
  }

  const size_t small_count = 2 * craft::TcpStream::max_write_buffers;
  const size_t small_size = 3;
  const size_t large_size = 4 * 1024 * 1024;
  std::vector<craft::Byte> data(2 * small_count * small_size + large_size);
  for (size_t i = 0; i < data.size(); ++i) {
    data[i] = static_cast<craft::Byte>(i * 7 + i / 256);
  }
  craft::ConstBufferSequence cbs;
  const craft::Byte* p = data.data();
  for (size_t i = 0; i < small_count; ++i, p += small_size) {
    cbs.append({ p, small_size });
  }
  cbs.append({ p, large_size });
  p += large_size;
  for (size_t i = 0; i < small_count; ++i, p += small_size) {
    cbs.append({ p, small_size });
  }

  size_t calls = 0;
  craft::ErrorCode write_ec;
  size_t written = 0;
  socket->async_write(cbs, [&](const craft::ErrorCode& ec, size_t n) {
    ++calls;
    write_ec = ec;
    written = n;
  });

  std::vector<craft::Byte> received;
  std::vector<craft::Byte> buf(1 << 16);
  for (size_t round = 0; calls == 0 || received.size() < data.size();
       ++round) {
    BOOST_REQUIRE(round < 1000000);
    ios.restart();
    ios.poll();
    const ssize_t n = ::read(fds[1], buf.data(), buf.size());
    if (n > 0) {
      received.insert(received.end(), buf.begin(), buf.begin() + n);
    } else {
      BOOST_REQUIRE(n < 0 && errno == EAGAIN);
    }
  }
  ios.restart();
  ios.poll();
  BOOST_REQUIRE_EQUAL(calls, 1);
  BOOST_REQUIRE(!write_ec);
  BOOST_REQUIRE_EQUAL(written, data.size());
  BOOST_REQUIRE(received == data);
  ::close(fds[1]);
}

// When the stream factory cannot connect, async_connect() reports the error
// together with a handle which never got a stream assigned. Destroying such a
// handle must not throw: the destructor is noexcept, so an exception escaping
// it terminates the process. Same for cancel(), which owners call while
// tearing down.
BOOST_AUTO_TEST_CASE(cluster_io_service_async_connect_failure_handle)
{
  craft::TcpStreamFactory stream_factory {};
  craft::RpcReader reader;
  craft::ClusterIoServiceParams io_params { 0. };
  craft::ClusterIoService io_service { stream_factory, reader, io_params,
    craft::ClusterIoService::allow_filter, "client" };

  // A UNIX socket path with nothing listening fails in ::connect() right
  // away, so the factory returns a null stream.
  const auto missing_sock
    = craft::fs::temp_directory_path() / "craft_ut_no_such_server.sock";
  craft::fs::remove(missing_sock);

  bool handler_called = false;
  std::shared_ptr<craft::IoService::connection_handle> handle;
  io_service.async_connect(craft::Address { missing_sock },
    [&handler_called, &handle](auto ec, auto connection_handle) {
      BOOST_REQUIRE(ec);
      BOOST_REQUIRE(connection_handle);
      handler_called = true;
      handle = std::move(connection_handle);
    });
  BOOST_REQUIRE(handler_called);

  BOOST_REQUIRE_NO_THROW(handle->cancel());
  BOOST_REQUIRE_NO_THROW(handle.reset());
}

namespace {
struct ConnectCountingStatusObserver : public craft::IoService::StatusObserver {
  size_t connected_count { 0 };
  size_t disconnected_count { 0 };
  void notify_connected(const Connection&) override { ++connected_count; }
  void notify_disconnected(ConnectionId) override { ++disconnected_count; }
};
} // namespace

// A non-blocking connect to a closed port makes the socket writable with
// ECONNREFUSED in SO_ERROR. This must be reported as a connect error, not
// as an established connection.
BOOST_AUTO_TEST_CASE(cluster_io_service_async_connect_refused)
{
  craft::TcpStreamFactory stream_factory {};
  craft::RpcReader reader;
  craft::ClusterIoServiceParams io_params { 0. };
  craft::ClusterIoService io_service { stream_factory, reader, io_params,
    craft::ClusterIoService::allow_filter, "client" };
  ConnectCountingStatusObserver observer;
  io_service.register_status_observer(&observer);

  unsigned short closed_port = 0;
  {
    boost::asio::io_context ios;
    boost::asio::ip::tcp::acceptor acceptor { ios,
      { boost::asio::ip::make_address("127.0.0.1"), 0 } };
    closed_port = acceptor.local_endpoint().port();
  }

  bool handler_called = false;
  craft::ErrorCode connect_ec;
  std::shared_ptr<craft::IoService::connection_handle> handle;
  io_service.async_connect(craft::Address { "127.0.0.1", closed_port },
    [&](auto ec, auto connection_handle) {
      handler_called = true;
      connect_ec = ec;
      handle = std::move(connection_handle);
    });
  while (! handler_called) {
    io_service.run_one();
  }

  BOOST_REQUIRE(connect_ec == craft::make_system_error_code(ECONNREFUSED));
  BOOST_REQUIRE_EQUAL(observer.connected_count, 0);
  handle.reset();
  BOOST_REQUIRE_EQUAL(observer.disconnected_count, 0);
  io_service.deregister_status_observer(&observer);
}

static size_t pending_connection_count(const craft::ClusterIoService& io_service)
{
  const auto state = io_service.as_ptree();
  const auto child = state.get_child_optional("pending_connections");
  return child ? child->size() : 0;
}

// A refused cluster connect must not notify status observers of a connect
// or a disconnect.
BOOST_AUTO_TEST_CASE(cluster_io_service_cluster_connect_refused)
{
  craft::TcpStreamFactory stream_factory {};
  craft::RpcReader reader;
  craft::ClusterIoServiceParams io_params { 0. };
  craft::ClusterIoService io_service { stream_factory, reader, io_params,
    craft::ClusterIoService::allow_filter, "client" };
  ConnectCountingStatusObserver observer;
  io_service.register_status_observer(&observer);

  unsigned short closed_port = 0;
  {
    boost::asio::io_context ios;
    boost::asio::ip::tcp::acceptor acceptor { ios,
      { boost::asio::ip::make_address("127.0.0.1"), 0 } };
    closed_port = acceptor.local_endpoint().port();
  }

  BOOST_REQUIRE(io_service.cluster_connect(craft::Id { "server" },
                  craft::Address { "127.0.0.1", closed_port })
    == craft::IoService::cluster_connect_result::success);
  BOOST_REQUIRE_EQUAL(pending_connection_count(io_service), 1);
  while (pending_connection_count(io_service) > 0) {
    io_service.run_one();
  }

  BOOST_REQUIRE_EQUAL(observer.connected_count, 0);
  BOOST_REQUIRE_EQUAL(observer.disconnected_count, 0);
  io_service.deregister_status_observer(&observer);
}

BOOST_FIXTURE_TEST_CASE(cluster_io_service_register_rest, client_server_fixture)
{
  bool read_complete = false;
  craft::IoService::rest_handler_type handler
    = [this, &read_complete](auto connection_handle, const std::string& query) {
        BOOST_REQUIRE(connection_handle);
        BOOST_REQUIRE(query == "query");
        server_connection_handle = std::move(connection_handle);
        read_complete = true;
      };
  server_io_service.register_rest("/0/rest/test", handler);
  bool write_complete = false;
  std::string request = "/0/rest/test?query\n";
  client_connection_handle->async_write(
    craft::ConstBuffer(request.data(), request.size()),
    [&write_complete](auto ec, auto) {
      BOOST_REQUIRE(! ec);
      write_complete = true;
    });
  client_io_service.run_one();
  BOOST_REQUIRE(write_complete);
  craft::log_info() << "wait accepted";
  server_io_service.run_one();
  craft::log_info() << "read complete";
  server_io_service.run_one();
  BOOST_REQUIRE(read_complete);
}

BOOST_AUTO_TEST_CASE(cluster_io_service_multiple_acceptors)
{
  craft::ClusterIoServiceParams io_params{0.};
  craft::TcpStreamFactory stream_factory{};
  craft::RpcReader reader;
  craft::ClusterIoService io_service{stream_factory, reader, io_params};

  // Test listening on multiple network addresses
  craft::Address tcp_addr1("127.0.0.1", 0);  // Port 0 = any available port
  craft::Address tcp_addr2("127.0.0.1", 0);

  // Listen on first address
  io_service.listen(tcp_addr1);
  BOOST_REQUIRE_EQUAL(io_service.acceptor_count(), 1);

  // Listen on second address
  io_service.listen(tcp_addr2);
  BOOST_REQUIRE_EQUAL(io_service.acceptor_count(), 2);

  // Verify we have two different listen addresses
  auto addresses = io_service.listen_addresses();
  BOOST_REQUIRE_EQUAL(addresses.size(), 2);
  BOOST_REQUIRE(addresses[0] != addresses[1]);

  // Test duplicate address detection
  io_service.listen(addresses[0]);  // Should be ignored
  BOOST_REQUIRE_EQUAL(io_service.acceptor_count(), 2);
}

BOOST_AUTO_TEST_CASE(cluster_io_service_mixed_acceptors)
{
  craft::ClusterIoServiceParams io_params{0.};
  craft::TcpStreamFactory stream_factory{};
  craft::RpcReader reader;
  craft::ClusterIoService io_service{stream_factory, reader, io_params};

  // Test listening on both network and Unix socket addresses
  craft::Address tcp_addr("127.0.0.1", 0);

  // Create socket path in the system temporary directory to keep Unix
  // socket paths within the platform-specific length limits.
  craft::fs::path socket_path
    = craft::fs::temp_directory_path() / "test_cluster_socket";
  craft::Address unix_addr(socket_path);

  // Clean up any existing socket file
  craft::fs::remove(socket_path);

  // Listen on TCP address
  io_service.listen(tcp_addr);
  BOOST_REQUIRE_EQUAL(io_service.acceptor_count(), 1);

  // Listen on Unix socket address
  io_service.listen(unix_addr);
  BOOST_REQUIRE_EQUAL(io_service.acceptor_count(), 2);

  // Verify we have two different types of addresses
  auto addresses = io_service.listen_addresses();
  BOOST_REQUIRE_EQUAL(addresses.size(), 2);

  bool has_network = false, has_unix = false;
  for (const auto& addr : addresses) {
    if (addr.type() == craft::Address::Type::network) {
      has_network = true;
    } else if (addr.type() == craft::Address::Type::unix_socket) {
      has_unix = true;
    }
  }
  BOOST_REQUIRE(has_network);
  BOOST_REQUIRE(has_unix);

  // Clean up
  craft::fs::remove(socket_path);
}

// A message sent over a UNIX-domain connection is delivered end to end. This
// exercises the synchronous send path taken for UNIX sockets in async_send()
// (the write is flushed directly rather than deferred via a posted callback),
// including the reentrancy contract it relies on: the flush runs while the
// connection mutex is held, so the write handler must stay deferred.
BOOST_AUTO_TEST_CASE(cluster_io_service_unix_send)
{
  craft::TcpStreamFactory stream_factory {};
  craft::RpcReader reader;
  craft::ClusterIoServiceParams io_params { 0. };
  const craft::Id client_id { "client" };
  const craft::Id server_id { "server" };
  const craft::IncarnationId incarnation { 1 };
  const craft::StateId state_id { "10000000-0000-0000-0000-000000000000" };
  const craft::Index session_token { 1 };

  craft::ClusterIoService client_io_service { stream_factory, reader, io_params,
    craft::ClusterIoService::allow_filter, "client" };
  craft::ClusterIoService server_io_service { stream_factory, reader, io_params,
    craft::ClusterIoService::allow_filter, "server" };

  auto client_conn = std::make_shared<connection_handler>();
  auto server_conn = std::make_shared<connection_handler>();
  client_io_service.register_handler(client_conn);
  server_io_service.register_handler(server_conn);

  const auto server_sock
    = craft::fs::temp_directory_path() / "craft_ut_unix_send.sock";
  craft::fs::remove(server_sock);
  // Listen on TCP first so listen_address() (advertised in service lists)
  // resolves to a network address; the UNIX socket is the transport the
  // client actually connects over.
  client_io_service.listen({ "127.0.0.1", 0 });
  server_io_service.listen({ "127.0.0.1", 0 });
  server_io_service.listen(craft::Address { server_sock });
  client_io_service.register_target(client_id, "client");
  server_io_service.register_target(server_id, "server");

  std::mutex mtx;
  std::condition_variable cv;
  bool client_saw_server { false };
  bool call_received { false };

  // register_target() also produces a local on_connect for the node's own
  // service; only react once the remote server's service is learned, which
  // means the connection is established.
  client_conn->expect_on_connect = [&](const craft::ServiceList& services) {
    for (const auto& s : services) {
      if (s.id() == server_id) {
        std::lock_guard<std::mutex> lock(mtx);
        client_saw_server = true;
        cv.notify_all();
      }
    }
  };
  server_io_service.register_handler(server_id,
    craft::Rpc::register_client_call,
    [&](const std::shared_ptr<const craft::Rpc>&) {
      std::lock_guard<std::mutex> lock(mtx);
      call_received = true;
      cv.notify_all();
    });

  std::thread server_thread { [&] { server_io_service.run(); } };
  std::thread client_thread { [&] { client_io_service.run(); } };

  // Connect to the server over the UNIX socket (posted for thread safety).
  client_io_service.post([&](const craft::error_code& ec) {
    if (! ec) {
      client_io_service.cluster_connect(
        server_id, craft::Address { server_sock });
    }
  });
  {
    std::unique_lock<std::mutex> lock(mtx);
    BOOST_REQUIRE(cv.wait_for(lock, std::chrono::seconds(10),
      [&] { return client_saw_server; }));
  }

  // Send a request from the client to the server over the UNIX connection.
  client_io_service.post([&](const craft::error_code& ec) {
    if (! ec) {
      client_io_service.send(
        std::make_shared<craft::RegisterClientCall>(client_id, state_id,
          incarnation,
          craft::ClientInfo { client_id, incarnation, state_id, session_token,
            std::chrono::seconds(15), craft::Buffer {},
            craft::ClientInfo::Capabilities::none }),
        server_id);
    }
  });
  {
    std::unique_lock<std::mutex> lock(mtx);
    BOOST_REQUIRE(cv.wait_for(
      lock, std::chrono::seconds(10), [&] { return call_received; }));
  }

  server_io_service.stop();
  client_io_service.stop();
  server_thread.join();
  client_thread.join();
  craft::fs::remove(server_sock);
}

BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_allowlist_accept_remote, client_server_fixture)
{
  auto filter_count = 0u;
  craft::ClusterIoService allowlist_io_service { stream_factory, reader,
    io_params,
    [&filter_count](const craft::Address& address) {
      ++filter_count;
      return address.ip().to_string() != "127.0.0.1";
    },
    "allowlist" };
  allowlist_io_service.listen({ "127.0.0.2", 0 });

  bool handler_called = false;
  client_io_service.async_connect(allowlist_io_service.listen_address(),
    [this, &handler_called](auto ec, auto handle) {
      BOOST_REQUIRE(!ec);
      BOOST_REQUIRE(handle);
      handler_called = true;
      client_connection_handle = std::move(handle);
    });
  client_io_service.run_one();    // Connect
  allowlist_io_service.run_one(); // Accept
  BOOST_REQUIRE(handler_called);
  BOOST_REQUIRE(client_connection_handle);

  auto callback_count = 0u;
  craft::Streambuf read_buffer;
  client_connection_handle->async_read(
    read_buffer,
    [&callback_count](auto ec, auto read) -> size_t {
      BOOST_REQUIRE(!ec);
      BOOST_REQUIRE_EQUAL(read, 0);
      ++callback_count;
      return 0;
    },
    [&callback_count](auto ec, auto read) {
      BOOST_REQUIRE(!ec);
      BOOST_REQUIRE_EQUAL(read, 0);
      ++callback_count;
    });
  client_io_service.run_one(); // Should EOF.
  BOOST_REQUIRE_EQUAL(callback_count, 2);
  BOOST_REQUIRE_EQUAL(filter_count, 1);
}

// Cluster name validation tests
BOOST_AUTO_TEST_CASE(cluster_name_valid)
{
  BOOST_REQUIRE(craft::is_valid_cluster_name("my-cluster"));
  BOOST_REQUIRE(craft::is_valid_cluster_name("MyCluster_1"));
  BOOST_REQUIRE(craft::is_valid_cluster_name("cluster.name.v2"));
  BOOST_REQUIRE(craft::is_valid_cluster_name("a"));
  BOOST_REQUIRE(craft::is_valid_cluster_name(std::string(64, 'a')));
}

BOOST_AUTO_TEST_CASE(cluster_name_invalid)
{
  BOOST_REQUIRE(!craft::is_valid_cluster_name(""));
  BOOST_REQUIRE(!craft::is_valid_cluster_name(std::string(65, 'a')));
  BOOST_REQUIRE(!craft::is_valid_cluster_name("cluster name"));
  BOOST_REQUIRE(!craft::is_valid_cluster_name("cluster/name"));
  BOOST_REQUIRE(!craft::is_valid_cluster_name("cluster?name"));
  BOOST_REQUIRE(!craft::is_valid_cluster_name("cluster&name"));
  BOOST_REQUIRE(!craft::is_valid_cluster_name("cluster=name"));
}

// Cluster name matching connection test
struct cluster_name_fixture {
  craft::TcpStreamFactory stream_factory{};
  craft::RpcReader reader;
  craft::ClusterIoServiceParams client_params{3.};
  craft::ClusterIoServiceParams server_params{3.};
  std::shared_ptr<connection_handler> client_handler;
  std::shared_ptr<connection_handler> server_handler;

  cluster_name_fixture()
    : client_handler { std::make_shared<connection_handler>() }
    , server_handler { std::make_shared<connection_handler>() }
  {
  }
};

BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_matching_cluster_name, cluster_name_fixture)
{
  client_params.cluster_name = "test-cluster";
  server_params.cluster_name = "test-cluster";

  craft::ClusterIoService client_io_service { stream_factory, reader,
    client_params, craft::ClusterIoService::allow_filter, "client" };
  craft::ClusterIoService server_io_service { stream_factory, reader,
    server_params, craft::ClusterIoService::allow_filter, "server" };

  BOOST_REQUIRE(client_io_service.get_cluster_name().has_value());
  BOOST_REQUIRE_EQUAL(*client_io_service.get_cluster_name(), "test-cluster");
  BOOST_REQUIRE(server_io_service.get_cluster_name().has_value());
  BOOST_REQUIRE_EQUAL(*server_io_service.get_cluster_name(), "test-cluster");

  client_io_service.listen({ "127.0.0.1", 0 });
  server_io_service.listen({ "127.0.0.1", 0 });
  client_io_service.register_target(craft::Id("client"), "client");
  server_io_service.register_target(craft::Id("server"), "server");
  client_io_service.register_handler(client_handler);
  server_io_service.register_handler(server_handler);

  // Consume local service registration events
  client_io_service.run_one();
  server_io_service.run_one();

  // Connect
  client_io_service.cluster_connect(
    craft::Id("server"), server_io_service.listen_address());

  // Server accept
  server_io_service.run_one();
  // Client connect notification
  client_io_service.run_one();
  // Client send handshake (with cluster_name)
  client_io_service.run_one();
  // Server wait accepted
  server_io_service.run_one();
  // Server handle handshake
  server_io_service.run_one();
  // Server send handshake response
  server_io_service.run_one();
  // Server send keepalive
  server_io_service.run_one();

  bool client_connected = false;
  client_handler->expect_on_connect
    = [&client_connected](const craft::ServiceList& services) {
        BOOST_REQUIRE(!services.empty());
        BOOST_REQUIRE(services.begin()->id() == craft::Id("server"));
        client_connected = true;
      };
  // Client handle handshake response
  client_io_service.run_one();
  // Client handle keepalive write
  client_io_service.run_one();

  BOOST_REQUIRE(client_connected);
}

BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_no_cluster_name_backward_compat, cluster_name_fixture)
{
  // No cluster_name set on either side - should work normally
  craft::ClusterIoService client_io_service { stream_factory, reader,
    client_params, craft::ClusterIoService::allow_filter, "client" };
  craft::ClusterIoService server_io_service { stream_factory, reader,
    server_params, craft::ClusterIoService::allow_filter, "server" };

  BOOST_REQUIRE(!client_io_service.get_cluster_name().has_value());
  BOOST_REQUIRE(!server_io_service.get_cluster_name().has_value());

  client_io_service.listen({ "127.0.0.1", 0 });
  server_io_service.listen({ "127.0.0.1", 0 });
  client_io_service.register_target(craft::Id("client"), "client");
  server_io_service.register_target(craft::Id("server"), "server");
  client_io_service.register_handler(client_handler);
  server_io_service.register_handler(server_handler);

  client_io_service.run_one();
  server_io_service.run_one();

  client_io_service.cluster_connect(
    craft::Id("server"), server_io_service.listen_address());

  server_io_service.run_one();
  client_io_service.run_one();
  client_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();

  bool client_connected = false;
  client_handler->expect_on_connect
    = [&client_connected](const craft::ServiceList& services) {
        BOOST_REQUIRE(!services.empty());
        BOOST_REQUIRE(services.begin()->id() == craft::Id("server"));
        client_connected = true;
      };
  client_io_service.run_one();
  client_io_service.run_one();

  BOOST_REQUIRE(client_connected);
}

BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_one_side_cluster_name, cluster_name_fixture)
{
  // Client has cluster_name, server does not - should fail
  client_params.cluster_name = "test-cluster";

  craft::ClusterIoService client_io_service { stream_factory, reader,
    client_params, craft::ClusterIoService::allow_filter, "client" };
  craft::ClusterIoService server_io_service { stream_factory, reader,
    server_params, craft::ClusterIoService::allow_filter, "server" };

  BOOST_REQUIRE(client_io_service.get_cluster_name().has_value());
  BOOST_REQUIRE(!server_io_service.get_cluster_name().has_value());

  client_io_service.listen({ "127.0.0.1", 0 });
  server_io_service.listen({ "127.0.0.1", 0 });
  client_io_service.register_target(craft::Id("client"), "client");
  server_io_service.register_target(craft::Id("server"), "server");
  client_io_service.register_handler(client_handler);
  server_io_service.register_handler(server_handler);

  client_io_service.run_one();
  server_io_service.run_one();

  client_io_service.cluster_connect(
    craft::Id("server"), server_io_service.listen_address());

  server_io_service.run_one();
  client_io_service.run_one();
  client_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();

  bool client_connected = false;
  client_handler->expect_on_connect
    = [&client_connected](const craft::ServiceList& services) {
        BOOST_REQUIRE(!services.empty());
        BOOST_REQUIRE(services.begin()->id() == craft::Id("server"));
        client_connected = true;
      };
  client_io_service.run_one();
  client_io_service.run_one();

  BOOST_REQUIRE(!client_connected);
}

BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_mismatching_cluster_name, cluster_name_fixture)
{
  // Different cluster names on client and server - connection should fail
  client_params.cluster_name = "cluster-A";
  server_params.cluster_name = "cluster-B";

  craft::ClusterIoService client_io_service { stream_factory, reader,
    client_params, craft::ClusterIoService::allow_filter, "client" };
  craft::ClusterIoService server_io_service { stream_factory, reader,
    server_params, craft::ClusterIoService::allow_filter, "server" };

  client_io_service.listen({ "127.0.0.1", 0 });
  server_io_service.listen({ "127.0.0.1", 0 });
  client_io_service.register_target(craft::Id("client"), "client");
  server_io_service.register_target(craft::Id("server"), "server");
  client_io_service.register_handler(client_handler);
  server_io_service.register_handler(server_handler);

  client_io_service.run_one();
  server_io_service.run_one();

  bool client_connected = false;
  client_handler->expect_on_connect
    = [&client_connected](const craft::ServiceList&) {
        client_connected = true;
      };

  client_io_service.cluster_connect(
    craft::Id("server"), server_io_service.listen_address());

  // Drive both sides through handshake attempt
  server_io_service.run_one();
  client_io_service.run_one();
  client_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  // Client receives failure response
  client_io_service.run_one();
  client_io_service.run_one();

  // Connection should NOT have been established
  BOOST_REQUIRE(!client_connected);
}

BOOST_FIXTURE_TEST_CASE(
  cluster_io_service_server_side_cluster_name_only, cluster_name_fixture)
{
  // Server has cluster_name, client does not - connection should fail
  server_params.cluster_name = "test-cluster";

  craft::ClusterIoService client_io_service { stream_factory, reader,
    client_params, craft::ClusterIoService::allow_filter, "client" };
  craft::ClusterIoService server_io_service { stream_factory, reader,
    server_params, craft::ClusterIoService::allow_filter, "server" };

  BOOST_REQUIRE(!client_io_service.get_cluster_name().has_value());
  BOOST_REQUIRE(server_io_service.get_cluster_name().has_value());

  client_io_service.listen({ "127.0.0.1", 0 });
  server_io_service.listen({ "127.0.0.1", 0 });
  client_io_service.register_target(craft::Id("client"), "client");
  server_io_service.register_target(craft::Id("server"), "server");
  client_io_service.register_handler(client_handler);
  server_io_service.register_handler(server_handler);

  client_io_service.run_one();
  server_io_service.run_one();

  bool client_connected = false;
  client_handler->expect_on_connect
    = [&client_connected](const craft::ServiceList&) {
        client_connected = true;
      };

  client_io_service.cluster_connect(
    craft::Id("server"), server_io_service.listen_address());

  // Drive both sides through handshake attempt
  server_io_service.run_one();
  client_io_service.run_one();
  client_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  server_io_service.run_one();
  // Client receives failure response
  client_io_service.run_one();
  client_io_service.run_one();

  // Connection should NOT have been established
  BOOST_REQUIRE(!client_connected);
}
