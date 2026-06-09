/*
 * Copyright (C) 2026 MariaDB plc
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

/*
 * Exercises the AppMeta blob the way the raft client and server do:
 *
 *   - the client serializes an mraftp::AppMeta into the opaque
 *     ClientInfo.appMeta (:Data) field (see make_app_meta() in
 *     raft_service.cc),
 *   - the server carries it into the client-session CcEvent and, at
 *     DEBUG log level, JSON-dumps the event -- which decodes appMeta
 *     back into an AppMeta via AppMetaHandler (capnp_handlers.cpp).
 *
 * The last step is where a real cluster crashes ("non-list pointer
 * where text was expected") and takes down the raft-server IO thread.
 * These cases reproduce build -> decode -> JSON-dump in isolation.
 */

#include "craft/client_rpc.hpp"
#include "craft/buffer.hpp"
#include "craft/const_buffer.hpp"
#include "craft/capnp_helpers.hpp"

#include "mraft/capnp_helpers.hpp"
#include "mraft/capnp_handlers.hpp"
#include "mraft/cert_meta.hpp"
#include "mraft_protocol.capnp.h"
#include "protocol.capnp.h"

#include <capnp/message.h>
#include <capnp/serialize.h>
#include <kj/exception.h>

#include <boost/test/unit_test.hpp>

#include <array>
#include <sstream>
#include <string>

namespace {

// Run fn and return the kj/capnp exception description (empty if it did
// not throw a kj::Exception). Used to confirm the failure matches the
// production "non-list pointer where text was expected" crash.
template <class Fn> std::string caught_kj_message(Fn&& fn)
{
  try
  {
    fn();
  }
  catch (const kj::Exception& e)
  {
    return std::string{e.getDescription().cStr()};
  }
  catch (...)
  {
    return "<non-kj exception>";
  }
  return {};
}

// Build the appMeta blob exactly like make_app_meta() in raft_service.cc:
// a flat mraftp::AppMeta message packed into a craft::Buffer.
craft::Buffer make_app_meta(const std::string& version,
                            const std::string& node_name,
                            const std::string& incoming_address,
                            const std::string& sst_address)
{
  craft::Buffer ret;
  craft::BufferOutputStream os{ret};
  mraft::write_helper<mraftp::AppMeta>(os, [&](auto builder) {
    builder.setVersion(version);
    builder.setNodeName(node_name);
    builder.setIncomingAddress(incoming_address);
    builder.setSstAddress(sst_address);
  });
  return ret;
}

} // namespace

BOOST_AUTO_TEST_SUITE(app_meta_test)

// 1. Encode/decode round-trip of the AppMeta blob itself.
BOOST_AUTO_TEST_CASE(app_meta_round_trip)
{
  const craft::Buffer blob =
    make_app_meta("12.3.2-1-MariaDB", "p1", "127.0.0.1:19000", "127.0.0.1:19003");

  BOOST_REQUIRE(! blob.empty());

  mraft::handle_helper<mraftp::AppMeta>(
    craft::ConstBuffer{blob}, [](auto reader) {
      BOOST_CHECK_EQUAL(std::string{reader.getVersion().cStr()},
                        "12.3.2-1-MariaDB");
      BOOST_CHECK_EQUAL(std::string{reader.getNodeName().cStr()}, "p1");
      BOOST_CHECK_EQUAL(std::string{reader.getIncomingAddress().cStr()},
                        "127.0.0.1:19000");
      BOOST_CHECK_EQUAL(std::string{reader.getSstAddress().cStr()},
                        "127.0.0.1:19003");
    });
}

// 2. JSON dump of the AppMeta struct directly (no field handler involved).
BOOST_AUTO_TEST_CASE(app_meta_json_dump)
{
  std::ostringstream oss;
  // Call the explicit-codec overload directly: the global-codec wrapper
  // dispatches to it through ADL, which only resolves the craft overload
  // when the write_func lambda is itself in namespace craft.
  craft::pretty_print_helper<mraftp::AppMeta>(
    oss,
    [](auto builder) {
      builder.setVersion("12.3.2-1-MariaDB");
      builder.setNodeName("p1");
      builder.setIncomingAddress("127.0.0.1:19000");
      builder.setSstAddress("127.0.0.1:19003");
    },
    craft::get_json_codec());

  BOOST_TEST_MESSAGE("AppMeta JSON: " << oss.str());
  BOOST_CHECK(oss.str().find("\"nodeName\"") != std::string::npos);
  BOOST_CHECK(oss.str().find("p1") != std::string::npos);
}

// 3. The production path: a ClientInfo carrying the appMeta blob is
//    JSON-dumped via the global codec, which runs AppMetaHandler to
//    decode the :Data field back into an AppMeta. This is the same
//    handler invoked when the leader logs the client-session CcEvent.
BOOST_AUTO_TEST_CASE(app_meta_json_dump_via_client_info)
{
  // Register AppMetaHandler on the global JSON codec (as the plugin does
  // at startup); without this appMeta is dumped as raw base64 instead of
  // a decoded struct.
  mraft::init_capnp_field_handlers();

  const craft::Buffer blob =
    make_app_meta("12.3.2-1-MariaDB", "p1", "127.0.0.1:19000", "127.0.0.1:19003");

  craft::Id id{"node1"};
  craft::StateId state_id = craft::StateId::random();
  craft::IncarnationId incarnation{1};
  craft::ClientInfo info{
    id, incarnation, state_id, /*session_token*/ 1,
    craft::Clock::duration(std::chrono::seconds(15)),
    craft::ConstBuffer{blob},
    craft::ClientInfo::Capabilities::result_reconstruction};

  std::ostringstream oss;
  oss << info; // ClientInfo::print -> pretty_print_helper -> AppMetaHandler

  BOOST_TEST_MESSAGE("ClientInfo JSON: " << oss.str());
  // If the handler ran, appMeta is a decoded struct, not base64 Data.
  BOOST_CHECK(oss.str().find("\"version\"") != std::string::npos);
  BOOST_CHECK(oss.str().find("p1") != std::string::npos);
}

// 4. Reproduction of the production crash. A ClientInfo whose appMeta is
//    non-empty but is NOT a valid AppMeta message (here a CertMeta blob,
//    standing in for whatever mismatched/corrupt bytes reach the
//    client-session CcEvent in the failing tests) is JSON-dumped at DEBUG
//    level. AppMetaHandler decodes it as an AppMeta with no validity guard
//    and getVersion() reads a struct pointer where Text is expected --
//    the exact failure that kills the raft-server IO thread.
BOOST_AUTO_TEST_CASE(app_meta_json_dump_wrong_typed_appmeta_via_client_info)
{
  mraft::init_capnp_field_handlers();

  craft::Buffer wrong_typed;
  {
    mraft::CertMeta cm;
    cm.seqno= 1;
    cm.depends_on= 0;
    cm.write(wrong_typed);
  }
  BOOST_REQUIRE(! wrong_typed.empty());

  craft::Id id{"node1"};
  craft::StateId state_id = craft::StateId::random();
  craft::IncarnationId incarnation{1};
  craft::ClientInfo info{
    id, incarnation, state_id, /*session_token*/ 1,
    craft::Clock::duration(std::chrono::seconds(15)),
    craft::ConstBuffer{wrong_typed},
    craft::ClientInfo::Capabilities::result_reconstruction};

  std::string out;
  const std::string err =
    caught_kj_message([&] { std::ostringstream o; o << info; out = o.str(); });
  BOOST_TEST_MESSAGE("wrong-typed appMeta dump: err='" << err
                                                       << "' out=" << out);

  // Contract: dumping a ClientInfo must never throw, even when its appMeta
  // blob is malformed. (With the bug present this fails with the production
  // capnp error; the IO thread that hits it dies and the cluster never
  // starts.)
  BOOST_CHECK(err.empty());
  // ...and the rest of the ClientInfo must still be rendered.
  BOOST_CHECK(out.find("node1") != std::string::npos);
}

// 5. The other manifestation of the same unguarded handler: a
//    present-but-empty appMeta. craft::ClientInfo::write_capnp skips an
//    empty meta_, so build the capnp ClientInfo directly to force it.
//    AppMetaHandler does &input[0] on a zero-length Data -- caught here as
//    an out-of-bounds access (debug); in a release build it reads adjacent
//    memory and parses garbage.
BOOST_AUTO_TEST_CASE(app_meta_json_dump_empty_appmeta_via_client_info)
{
  mraft::init_capnp_field_handlers();

  std::string out;
  const std::string err = caught_kj_message([&] {
    std::ostringstream oss;
    craft::pretty_print_helper<craftp::ClientInfo>(
      oss,
      [](auto builder) {
        const std::array<craft::Byte, 5> id{{'n', 'o', 'd', 'e', '1'}};
        builder.setId(::capnp::Data::Reader{
          reinterpret_cast<const kj::byte*>(id.data()), id.size()});
        builder.setIncarnation(1);
        const std::array<craft::Byte, 16> sid{};
        builder.setStateId(::capnp::Data::Reader{
          reinterpret_cast<const kj::byte*>(sid.data()), sid.size()});
        builder.setSessionToken(1);
        builder.setSessionTimeoutMs(15000);
        builder.initAppMeta(0); // present but zero-length appMeta
        builder.setCapResultReconstruction(true);
      },
      craft::get_json_codec());
    out = oss.str();
  });
  BOOST_TEST_MESSAGE("empty-appMeta dump: err='" << err << "' out=" << out);

  // Same contract: an empty appMeta must not throw (the unguarded &input[0]
  // is out-of-bounds in debug and a garbage read in release).
  BOOST_CHECK(err.empty());
  BOOST_CHECK(out.find("node1") != std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()
