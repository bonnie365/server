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

#include "mraft/cert_meta.hpp"

#include "craft/buffer.hpp"
#include "craft/capnp_helpers.hpp"
#include "craft/const_buffer.hpp"
#include "mraft/capnp_helpers.hpp"
#include "mraft_protocol.capnp.h"

#include <capnp/message.h>
#include <capnp/serialize.h>
#include <kj/exception.h>

#include <boost/test/unit_test.hpp>

#include <string>

BOOST_AUTO_TEST_SUITE(cert_meta_test)

BOOST_AUTO_TEST_CASE(cert_meta_round_trip)
{
  mraft::CertMeta original;
  original.seqno= 42;
  original.depends_on= 41;
  original.annotation= "test annotation";
  original.victim_key_path= "victim/path";
  original.granted_key_path= "granted/path";

  craft::Buffer buf;
  original.write(buf);

  mraft::CertMeta restored;
  BOOST_REQUIRE(restored.read(buf) == mraft::ReadStatus::ok);
  BOOST_CHECK_EQUAL(restored.seqno, original.seqno);
  BOOST_CHECK_EQUAL(restored.depends_on, original.depends_on);
  BOOST_CHECK_EQUAL(restored.annotation, original.annotation);
  BOOST_CHECK_EQUAL(restored.victim_key_path, original.victim_key_path);
  BOOST_CHECK_EQUAL(restored.granted_key_path, original.granted_key_path);
}

BOOST_AUTO_TEST_CASE(vote_result_round_trip)
{
  mraft::VoteResult original;
  original.vote_result= mraftp::VoteResult::PASSED;
  original.winning_vote= {std::byte{0xde}, std::byte{0xad}, std::byte{0xbe},
    std::byte{0xef}};
  original.commit_cut= 100;

  craft::Buffer buf;
  original.write(buf);

  mraft::VoteResult restored;
  BOOST_REQUIRE(restored.read(buf) == mraft::ReadStatus::ok);
  BOOST_CHECK(restored.vote_result == original.vote_result);
  BOOST_CHECK(restored.winning_vote == original.winning_vote);
  BOOST_CHECK_EQUAL(restored.commit_cut, original.commit_cut);
}

BOOST_AUTO_TEST_CASE(cert_meta_buffer_rejected_by_vote_reader)
{
  mraft::CertMeta cert;
  cert.seqno= 7;
  cert.depends_on= 6;

  craft::Buffer buf;
  cert.write(buf);

  // The wire format now wraps CertMeta in a CertResult union with arm
  // 'cert'. A reader that expects the 'vote' arm must reject it as a
  // hard error -- not as an unknown_arm passthrough -- since the
  // mismatch indicates a logic bug or wire corruption.
  mraft::VoteResult vote;
  BOOST_CHECK(vote.read(buf) == mraft::ReadStatus::error);
}

BOOST_AUTO_TEST_CASE(vote_result_buffer_rejected_by_cert_reader)
{
  mraft::VoteResult vote;
  vote.vote_result= mraftp::VoteResult::IGNORED;
  vote.commit_cut= 9;

  craft::Buffer buf;
  vote.write(buf);

  // Symmetric: a CertMeta reader must reject a buffer carrying the
  // 'vote' arm of CertResult as a hard error.
  mraft::CertMeta cert;
  BOOST_CHECK(cert.read(buf) == mraft::ReadStatus::error);
}

// A buffer whose CertResult carries the forward-compat 'unknown' arm
// is not corruption -- it just means the peer is running a newer
// schema. Both readers must surface this as ReadStatus::unknown_arm
// so callers can distinguish it from a real error and ignore it
// without asserting (matches the deliver_request UNKNOWN convention).
BOOST_AUTO_TEST_CASE(unknown_arm_distinguished_from_error)
{
  craft::Buffer buf;
  {
    capnp::MallocMessageBuilder message;
    auto root= message.initRoot<mraftp::CertResult>();
    auto unknown= root.initUnknown(4);
    // Contents don't matter; the readers must ignore the arm.
    unknown[0]= 0xde;
    unknown[1]= 0xad;
    unknown[2]= 0xbe;
    unknown[3]= 0xef;
    mraft::BufferedOutputStream ostream{buf};
    capnp::writeMessage(ostream, message);
  }

  mraft::CertMeta cert;
  BOOST_CHECK(cert.read(buf) == mraft::ReadStatus::unknown_arm);

  mraft::VoteResult vote;
  BOOST_CHECK(vote.read(buf) == mraft::ReadStatus::unknown_arm);
}

// Root cause of the raft-server CC-dump crash. cert_meta is written wrapped
// in a CertResult union (CertMeta::write -> initRoot<CertResult>), and the
// certifier sets it on every certified CcEvent. The JSON dump handler
// (CertMetaHandler) instead decodes cert_meta as a *bare* mraftp::CertMeta
// (handle_helper<mraftp::CertMeta>). Reading CertMeta.annot (its first
// pointer field) then lands on the CertResult union's struct pointer and
// throws the exact production error -- this, not appMeta, is what kills the
// raft-server IO thread when a client-registration CcEvent is logged.
BOOST_AUTO_TEST_CASE(cert_meta_wire_format_mismatches_bare_certmeta_reader)
{
  mraft::CertMeta cm;
  cm.seqno= 5;
  cm.depends_on= 4;
  craft::Buffer buf;
  cm.write(buf); // CertResult-wrapped, exactly as the certifier writes it

  // Wrapper-aware reader (what the certifier uses) is fine.
  mraft::CertMeta restored;
  BOOST_CHECK(restored.read(buf) == mraft::ReadStatus::ok);

  // The JSON handler's bare-CertMeta read path throws on the same bytes.
  std::string err;
  try
  {
    mraft::handle_helper<mraftp::CertMeta>(
      craft::ConstBuffer{buf},
      [](auto reader) { (void) std::string{reader.getAnnot().cStr()}; });
  }
  catch (const kj::Exception& e)
  {
    err= std::string{e.getDescription().cStr()};
  }
  BOOST_TEST_MESSAGE("bare-CertMeta read of CertResult blob threw: " << err);
  BOOST_CHECK(err.find("text was expected") != std::string::npos);
}

// The fix: decoding cert_meta as CertResult (its real wire type) renders it
// without throwing, so a logged CcEvent's cert_meta no longer crashes the
// raft-server IO thread.
BOOST_AUTO_TEST_CASE(cert_meta_decoded_as_certresult_renders)
{
  mraft::CertMeta cm;
  cm.seqno= 5;
  cm.depends_on= 4;
  craft::Buffer buf;
  cm.write(buf);

  std::string json;
  BOOST_REQUIRE_NO_THROW(mraft::handle_helper<mraftp::CertResult>(
    craft::ConstBuffer{buf}, [&](auto reader) {
      json= craft::get_json_codec().encode(reader).cStr();
    }));
  BOOST_TEST_MESSAGE("CertResult JSON: " << json);
  BOOST_CHECK(json.find("cert") != std::string::npos); // active union arm
}

BOOST_AUTO_TEST_SUITE_END()
