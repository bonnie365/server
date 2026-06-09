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

#include "mraft/cert_meta.hpp"

#include "mraft_protocol.capnp.h"
#include "mraft/capnp_helpers.hpp"
#include "craft/buffer.hpp"
#include "craft/const_buffer.hpp"
#include "craft/logger.hpp"

#include <capnp/serialize-packed.h>
#include <kj/exception.h>
#include <iomanip>
#include <ostream>

namespace {

const char *cert_result_arm_name(mraftp::CertResult::Which which)
{
  switch (which)
  {
  case mraftp::CertResult::Which::CERT: return "cert";
  case mraftp::CertResult::Which::VOTE: return "vote";
  case mraftp::CertResult::Which::UNKNOWN: return "unknown";
  }
  return "?";
}

} // namespace

void mraft::CertMeta::write(craft::Buffer &buf) const
{
  assert(buf.empty());
  capnp::MallocMessageBuilder message;
  auto root= message.initRoot<mraftp::CertResult>();
  auto builder= root.initCert();

  builder.setSeqno(seqno);
  builder.setDependsOnOffset(seqno - depends_on);
  if (!annotation.empty())
  {
    builder.setAnnot(annotation);
  }
  if (!victim_key_path.empty())
  {
    builder.setVictimKeyPath(victim_key_path);
  }
  if (!granted_key_path.empty())
  {
    builder.setGrantedKeyPath(granted_key_path);
  }

  mraft::BufferedOutputStream ostream{buf};
  capnp::writeMessage(ostream, message);
}

mraft::ReadStatus mraft::CertMeta::read(const craft::ConstBuffer &buf)
try
{
  mraftp::CertResult::Which arm= mraftp::CertResult::Which::CERT;
  mraft::handle_helper<mraftp::CertResult>(buf, [&](const auto root) {
    arm= root.which();
    if (arm != mraftp::CertResult::Which::CERT)
    {
      return;
    }
    const auto reader= root.getCert();
    seqno= reader.getSeqno();
    depends_on= seqno - reader.getDependsOnOffset();
    if (reader.hasAnnot())
    {
      annotation= reader.getAnnot();
    }
    if (reader.hasVictimKeyPath())
    {
      victim_key_path= reader.getVictimKeyPath();
    }
    if (reader.hasGrantedKeyPath())
    {
      granted_key_path= reader.getGrantedKeyPath();
    }
  });
  if (arm == mraftp::CertResult::Which::UNKNOWN)
  {
    craft::log_warning()
      << "Ignoring CertResult.unknown arm (forward-compat passthrough)"
         " while reading CertMeta";
    return ReadStatus::unknown_arm;
  }
  if (arm != mraftp::CertResult::Which::CERT)
  {
    craft::log_error() << "CertResult union arm is not 'cert', got '"
                       << cert_result_arm_name(arm) << "'";
    return ReadStatus::error;
  }
  return ReadStatus::ok;
}
catch (const kj::Exception &e)
{
  auto desc= e.getDescription();
  craft::log_error() << desc.cStr();
  return ReadStatus::error;
}
catch (...)
{
  craft::log_error() << "Unknown exception";
  return ReadStatus::error;
}

void mraft::CertMeta::print(std::ostream& os) const
{
  os << "seqno: " << seqno << ", depends_on: " << depends_on;
}

void mraft::VoteResult::write(craft::Buffer &buf) const
{
  assert(buf.empty());
  capnp::MallocMessageBuilder message;
  auto root= message.initRoot<mraftp::CertResult>();
  auto builder= root.initVote();

  builder.setVoteResult(vote_result);
  if (!winning_vote.empty())
  {
    builder.setVoteId(craft::data_reader(winning_vote));
  }
  builder.setCommitCut(commit_cut);

  mraft::BufferedOutputStream ostream{buf};
  capnp::writeMessage(ostream, message);
}

mraft::ReadStatus mraft::VoteResult::read(const craft::ConstBuffer &buf)
try
{
  mraftp::CertResult::Which arm= mraftp::CertResult::Which::VOTE;
  mraft::handle_helper<mraftp::CertResult>(buf, [&](const auto root) {
    arm= root.which();
    if (arm != mraftp::CertResult::Which::VOTE)
    {
      return;
    }
    const auto reader= root.getVote();
    vote_result= reader.getVoteResult();
    if (reader.hasVoteId())
    {
      winning_vote= craft::read_data_vector(reader.getVoteId());
    }
    commit_cut= reader.getCommitCut();
  });
  if (arm == mraftp::CertResult::Which::UNKNOWN)
  {
    craft::log_warning()
      << "Ignoring CertResult.unknown arm (forward-compat passthrough)"
         " while reading VoteResult";
    return ReadStatus::unknown_arm;
  }
  if (arm != mraftp::CertResult::Which::VOTE)
  {
    craft::log_error() << "CertResult union arm is not 'vote', got '"
                       << cert_result_arm_name(arm) << "'";
    return ReadStatus::error;
  }
  return ReadStatus::ok;
}
catch (const kj::Exception &e)
{
  auto desc= e.getDescription();
  craft::log_error() << desc.cStr();
  return ReadStatus::error;
}
catch (...)
{
  craft::log_error() << "Unknown exception";
  return ReadStatus::error;
}

void mraft::VoteResult::print(std::ostream& os) const
{
  os << "vote_result: " << vote_result << ", commit_cut: " << commit_cut;
}

std::ostream &operator<<(std::ostream &os, mraftp::VoteResult res)
{
  switch (res)
  {
  case mraftp::VoteResult::PASSED:
    os << "PASSED";
    return os;
  case mraftp::VoteResult::IGNORED:
    os << "IGNORED";
    return os;
  case mraftp::VoteResult::CANCELED:
    os << "CANCELED";
    return os;
  case mraftp::VoteResult::NONE:
    os << "NONE";
    return os;
  }
  os << "<undefined>";
  return os;
}

std::ostream& mraft::print_byte_vector(
  std::ostream& os, const std::vector<std::byte>& data)
{
  if (data.empty()) {
    os << "<empty>";
    return os;
  }

  os << "text:[";
  for (const auto& byte : data) {
    unsigned char c = static_cast<unsigned char>(byte);
    if (std::isprint(c) && c != '\\' && c != ']') {
      os << c;
    } else {
      os << "\\x" << std::hex << std::setfill('0') << std::setw(2)
         << static_cast<unsigned int>(c) << std::dec;
    }
  }
  os << "]";
  return os;
}

std::string mraft::vote_to_string(const std::vector<std::byte>& data)
{
  std::ostringstream ss;
  print_byte_vector(ss, data);
  return ss.str();
}
