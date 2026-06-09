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

#include "craft/event.hpp"
#include "craft/client_rpc.hpp"
#include "craft/logger.hpp"

#include <capnp/message.h>

#include <boost/optional.hpp>
#include <boost/optional/optional_io.hpp>
#include <boost/test/unit_test.hpp>

#include <malloc.h>


/* Print size information about event class t to stdout.

   Parameters:
       t             a datatype (example craft::CcEvent)
       ptr1, ptr2    pointers to events allocated with consecutive new() calls
       info1, info2  mallinfo structs obtained before and after a new() call
*/
#define PRINT_TYPE_SIZE(t, ptr1, ptr2, info1, info2)                           \
  {                                                                            \
    std::ostringstream os;                                                     \
    os << #t << "\n";                                                          \
    os << "    sizeof(" << #t << ") = " << sizeof(t) << "\n";                  \
    os << "    size by pointer arithmetic = " << (ptr2 - ptr1) << "\n";        \
    os << "    (ptr 1 = " << ptr1 << " ptr 2 " << ptr2 << ")\n";               \
    os << "    mallinfo.uordblcks = " << (info2.uordblks - info1.uordblks)     \
       << "\n";                                                                \
    os << "    in_mem_size()      = " << ptr1->in_mem_size();                  \
    BOOST_TEST_MESSAGE(os.str());                                              \
  }

/* This test prints size information about craft::Event types. */
BOOST_AUTO_TEST_CASE(event_sizes)
{
  /* Disable compiler warning about deprecated functions in this
     function.  We use the deprecated library function mallocinfo(3)
     for getting information about heap memory usage.
  */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  struct mallinfo info1, info2;

  const craft::StateId state_id { "10000000-0000-0000-0000-000000000000"};

  auto cc_event_1 = new craft::CcEvent { 14, 3, { { "cli" }, 5 },
    craft::CcEvent::origin_role::client,
    { { { "s1" }, state_id, 1, "leader", { "127.0.0.1", 10001 }, 0, 7, 0 },
      { { "s2" }, state_id, 1, "follower", { "127.0.0.1", 10002 }, 0, 6, 0 } },
    { { { "a1" }, craft::IncarnationId { 3 }, state_id, 4,
      std::chrono::seconds(15) } },
    { { { "c1" }, craft::IncarnationId { 3 }, state_id, 6,
      std::chrono::seconds(15), craft::Buffer {},
      craft::ClientInfo::Capabilities::none } },
    craft::Buffer {} };
  info1 = mallinfo();
  auto cc_event_2 = new craft::CcEvent { 14, 3, { { "cli" }, 5 },
    craft::CcEvent::origin_role::client,
    { { { "s1" }, state_id, 1, "leader", { "127.0.0.1", 10001 }, 0, 7, 0 },
      { { "s2" }, state_id, 1, "follower", { "127.0.0.1", 10002 }, 0, 6, 0 } },
    { { { "a1" }, craft::IncarnationId { 3 }, state_id, 4,
      std::chrono::seconds(15) } },
    { { { "c1" }, craft::IncarnationId { 3 }, state_id, 6,
      std::chrono::seconds(15), craft::Buffer {},
      craft::ClientInfo::Capabilities::none } },
    craft::Buffer {} };
  info2 = mallinfo();
  PRINT_TYPE_SIZE(craft::CcEvent, cc_event_1, cc_event_2, info1, info2);
  delete cc_event_1;
  delete cc_event_2;

  craft::Buffer data;
  std::string bytes(10000, 'a');
  data.append("foo", strlen("foo"));
  data.append(bytes.data(), bytes.size());
  auto request_event_1 =
      new craft::RequestEvent (2, // index
                               6, // term
                               craft::RpcId(craft::Id("1"), 345),
                               craft::IncarnationId(254),
                               craft::Id("s1"), data);
  info1 =  mallinfo();
  auto request_event_2 =
      new craft::RequestEvent (2, // index
                               6, // term
                               craft::RpcId(craft::Id("1"), 345),
                               craft::IncarnationId(254),
                               craft::Id("s1"), data);

  info2 = mallinfo();
  PRINT_TYPE_SIZE(craft::RequestEvent, request_event_1, request_event_2,
                  info1, info2);
  delete request_event_1;
  delete request_event_2;
  craft::Id client_id_1 { "client1" };
  craft::Id client_id_2 { "client2" };

  // TODO: Checkpoint event

  auto admin_event1 = craft::AdminCommandEvent::make_query(
    craft::Index{2}, craft::Term{1},
    craft::RpcId{craft::Id{"a1"}, 1}, craft::IncarnationId{1},
    craftp::AdminCommandEvent::Query::What::CLUSTER_STATUS);
  info1 = mallinfo();
  auto admin_event2 = craft::AdminCommandEvent::make_query(
    craft::Index{2}, craft::Term{1},
    craft::RpcId{craft::Id{"a1"}, 1}, craft::IncarnationId{1},
    craftp::AdminCommandEvent::Query::What::CLUSTER_STATUS);
  info2 = mallinfo();
  PRINT_TYPE_SIZE(craft::AdminCommandEvent, admin_event1.get(), admin_event2.get(),
                  info1, info2);

  craft::ClientConfigCall call { craft::ClientCallParams{
    client_id_1, state_id, craft::RpcId{craft::Id{"a1"}, 1},
    craft::IncarnationId{1}, craft::Id{}, 0 } };
  auto client_event1 = new craft::ClientConfigEvent(2, 6, call);
  info1 = mallinfo();
  auto client_event2 = new craft::ClientConfigEvent(2, 6, call);
  info2 = mallinfo();
  PRINT_TYPE_SIZE(craft::ClientConfigEvent, client_event1, client_event2,
                  info1, info2);
  delete client_event1;
  delete client_event2;
#pragma GCC diagnostic pop
}

BOOST_AUTO_TEST_CASE(event_cc_event)
{
  const craft::StateId state_id { "10000000-0000-0000-0000-000000000000"};

  craft::CcEvent event { 14, 3, { { "cli" }, 5 },
    craft::CcEvent::origin_role::client,
    { { { "s1" }, state_id, 1, "leader", { "127.0.0.1", 10001 }, 0, 7, 0 },
      { { "s2" }, state_id, 1, "follower", { "127.0.0.1", 10002 }, 0, 6, 0 } },
    { { { "a1" }, craft::IncarnationId { 3 }, state_id, 4,
      std::chrono::seconds(15) } },
    { { { "c1" }, craft::IncarnationId { 3 }, state_id, 6,
      std::chrono::seconds(15), craft::Buffer {},
    craft::ClientInfo::Capabilities::none } },
    craft::Buffer {} };
  ::capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Event>();
  event.write_capnp(builder);
  auto reader = builder.asReader();
  auto read_event = craft::read_event(reader);

  BOOST_REQUIRE(read_event->type() == craft::Event::cc);
  auto read_cc = static_cast<const craft::CcEvent*>(read_event.get());
  BOOST_REQUIRE(read_cc->term() == event.term());
  BOOST_REQUIRE(read_cc->index() == event.index());
  BOOST_REQUIRE(read_cc->rpc_id() == event.rpc_id());
  BOOST_REQUIRE(read_cc->origin_role() == event.origin_role());
  BOOST_REQUIRE(read_cc->admins() == event.admins());
  BOOST_REQUIRE(read_cc->clients() == event.clients());
  BOOST_REQUIRE(read_cc->servers() == event.servers());
  BOOST_REQUIRE(read_cc->cert_result() == event.cert_result());
}

BOOST_AUTO_TEST_CASE(event_request_event)
{
  craft::Buffer data;
  data.append("foo", strlen("foo"));
  craft::RequestEvent event(2, // index
    6,                         // term
    craft::RpcId(craft::Id("1"), 345), craft::IncarnationId(254),
    craft::Id("s1"), data);
  event.cert_result(craft::Certifier::conflict);

  BOOST_REQUIRE(event.type() == craft::Event::request);
  BOOST_REQUIRE(event.term() == 6);
  BOOST_REQUIRE(event.index() == 2);
  BOOST_REQUIRE(event.rpc_id() == craft::RpcId(craft::Id("1"), 345));
  BOOST_REQUIRE(event.incarnation().get() == 254);
  BOOST_REQUIRE(event.proximate_server() == craft::Id("s1"));

  ::capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Event>();
  event.write_capnp(builder);
  auto reader = builder.asReader();

  auto read_event = craft::read_event(reader);

  BOOST_REQUIRE(read_event->type() == craft::Event::request);
  const auto re(static_cast<const craft::RequestEvent*>(read_event.get()));

  BOOST_REQUIRE(read_event->term() == 6);
  BOOST_REQUIRE(read_event->index() == 2);
  BOOST_REQUIRE(read_event->rpc_id() == craft::RpcId(craft::Id("1"), 345));
  BOOST_REQUIRE(re->incarnation().get() == 254);
  BOOST_REQUIRE(re->cert_result() == craft::Certifier::result::conflict);
}

struct handler : craft::AdminCommandEvent::event_handler {
  void handle_query(craftp::AdminCommandEvent::Query::What q) override { query = q; }
  void handle_request(const craft::ConstBuffer& data) override
  {
    request = data;
  }
  void handle_error(craftp::AdminCommandEvent::Error::What what) override
  {
    error = what;
  }
  handler(const craft::AdminCommandEvent& e)
    : event { e }
  {
  }
  const craft::AdminCommandEvent& event;
  boost::optional<craftp::AdminCommandEvent::Query::What> query {};
  boost::optional<craft::Buffer> request {};
  boost::optional<craftp::AdminCommandEvent::Error::What> error {};
};

BOOST_AUTO_TEST_CASE(event_admin_command_event_query)
{
  auto event = craft::AdminCommandEvent::make_query(
    craft::Index{2}, craft::Term{1},
    craft::RpcId{craft::Id{"a1"}, 1}, craft::IncarnationId{1},
    craftp::AdminCommandEvent::Query::What::CLUSTER_STATUS);

  ::capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Event>();
  event->write_capnp(builder);
  auto reader = builder.asReader();
  auto read_event = craft::read_event(reader);

  BOOST_REQUIRE(read_event->type() == craft::Event::admin_command);
  auto read_ac = static_cast<const craft::AdminCommandEvent*>(read_event.get());
  handler h { *read_ac };
  read_ac->handle_event(h);
  BOOST_REQUIRE(
    h.query == craftp::AdminCommandEvent::Query::What::CLUSTER_STATUS);
  BOOST_REQUIRE(h.request == boost::none);
}

BOOST_AUTO_TEST_CASE(event_admin_command_event_request)
{
  std::string str { "abc" };
  craft::Buffer request { str.data(), str.data() + str.size() };
  auto event = craft::AdminCommandEvent::make_request(
    craft::Index{2}, craft::Term{1},
    craft::RpcId{craft::Id{"a1"}, 1}, craft::IncarnationId{1},
    request);

  ::capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Event>();
  event->write_capnp(builder);
  auto reader = builder.asReader();
  auto read_event = craft::read_event(reader);

  BOOST_REQUIRE(read_event->type() == craft::Event::admin_command);
  auto read_ac = static_cast<const craft::AdminCommandEvent*>(read_event.get());
  handler h { *read_ac };
  read_ac->handle_event(h);
  BOOST_REQUIRE(h.request == request);
  BOOST_REQUIRE(h.query == boost::none);
}

BOOST_AUTO_TEST_CASE(event_admin_command_event_error_add_server_already_exists)
{
  auto event = craft::AdminCommandEvent::make_error(
    craft::Index{2}, craft::Term{1},
    craft::RpcId{craft::Id{"a1"}, 1}, craft::IncarnationId{1},
    craftp::AdminCommandEvent::Error::What::ADD_SERVER_ALREADY_EXISTS, "error");
  handler h { *event };
  event->handle_event(h);
  BOOST_REQUIRE(
    h.error == craftp::AdminCommandEvent::Error::What::ADD_SERVER_ALREADY_EXISTS);
}

BOOST_AUTO_TEST_CASE(event_admin_command_event_error_remove_server_not_found)
{
  auto event = craft::AdminCommandEvent::make_error(
    craft::Index{2}, craft::Term{1},
    craft::RpcId{craft::Id{"a1"}, 1}, craft::IncarnationId{1},
    craftp::AdminCommandEvent::Error::What::SERVER_NOT_FOUND, "error");
  handler h { *event };
  event->handle_event(h);
  BOOST_REQUIRE(
    h.error == craftp::AdminCommandEvent::Error::What::SERVER_NOT_FOUND);
}

BOOST_AUTO_TEST_CASE(event_set)
{

  craft::Buffer buf;
  buf.append("data", strlen("data"));

  auto event = craft::make_event<craft::RequestEvent>(1, 6,
    craft::RpcId(craft::Id::random(), 3546), craft::IncarnationId(254),
    craft::Id::nil(), buf);

  craft::EventSet events;
  bool inserted(events.insert(event).second);
  BOOST_REQUIRE(inserted == true);

  inserted = events.insert(event).second;
  BOOST_REQUIRE(inserted == false);

  event = craft::make_event<craft::RequestEvent>(2, 6,
    craft::RpcId(craft::Id::random(), 3546), craft::IncarnationId(777),
    craft::Id::nil(), buf);
  inserted = events.insert(event).second;
  BOOST_REQUIRE(inserted == true);

  BOOST_REQUIRE((*events.begin())->index() == 1);
  BOOST_REQUIRE((*events.rbegin())->index() == 2);
}
