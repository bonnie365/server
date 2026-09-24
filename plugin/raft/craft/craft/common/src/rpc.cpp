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

#include "craft/rpc.hpp"
#include "craft/client_rpc.hpp"
#include "craft/leader_tracker_rpc.hpp"

#include "craft/capnp_helpers.hpp"
#include "craft/logger.hpp"
#include "runtime_assert.hpp"

#include "craft/exception.hpp"

#include <capnp/pretty-print.h>
#include <capnp/serialize-packed.h>
#include <kj/io.h>

const char* craft::Rpc::type_str(craft::Rpc::type_id type)
{
  const char* ret;
  switch (type) {
  case append_entries_call:
    ret = "aec";
    break;
  case append_entries_result:
    ret = "aer";
    break;
  case request_vote_call:
    ret = "rvc";
    break;
  case request_vote_result:
    ret = "rvr";
    break;
  case pre_vote_call:
    ret = "pvc";
    break;
  case pre_vote_result:
    ret = "pvr";
    break;
  case register_admin_call:
    ret = "rac";
    break;
  case register_admin_result:
    ret = "rar";
    break;
  case unregister_admin_call:
    ret = "uac";
    break;
  case unregister_admin_result:
    ret = "uar";
    break;
  case admin_command_call:
    ret = "acc";
    break;
  case admin_command_result:
    ret = "acr";
    break;
  case register_client_call:
    ret = "rcc";
    break;
  case register_client_result:
    ret = "rcr";
    break;
  case unregister_client_call:
    ret = "ucc";
    break;
  case unregister_client_result:
    ret = "ucr";
    break;
  case client_request_call:
    ret = "crc";
    break;
  case client_request_result:
    ret = "crr";
    break;
  case client_config_call:
    ret = "ccc";
    break;
  case client_config_result:
    ret = "ccr";
    break;
  case client_feedback_call:
    ret = "cfc";
    break;
  case leader_request_call:
    ret = "lrc";
    break;
  case leader_request_result:
    ret = "lrr";
    break;
  case fake:
    ret = "fake";
    break;
  default:
    ret = "unknown";
    break;
  }
  return ret;
}

void craft::Rpc::write_capnp(craftp::Rpc::Builder& builder) const
{
  do_write_capnp(builder);
}

void craft::Rpc::read_capnp(craftp::Rpc::Reader& reader)
{
  do_read_capnp(reader);
}

std::shared_ptr<const craft::Rpc> craft::read_rpc(craftp::Rpc::Reader& reader)
try {
  std::shared_ptr<Rpc> ret;

  using which = craftp::Rpc::Which;
  switch (reader.which()) {
  case which::CLIENT_REQUEST_CALL:
    ret = craft::pool_alloc<ClientRequestCall>::allocate_shared();
    break;
  case which::CLIENT_REQUEST_RESULT:
    ret = craft::pool_alloc<ClientRequestResult>::allocate_shared();
    break;
  case which::CLIENT_CONFIG_CALL:
    ret = std::make_shared<ClientConfigCall>();
    break;
  case which::CLIENT_CONFIG_RESULT:
    ret = std::make_shared<ClientConfigResult>();
    break;
  case which::CLIENT_FEEDBACK_CALL:
    ret = std::make_shared<ClientFeedbackCall>();
    break;
  case which::REGISTER_CLIENT_CALL:
    ret = std::make_shared<RegisterClientCall>();
    break;
  case which::REGISTER_CLIENT_RESULT:
    ret = std::make_shared<RegisterClientResult>();
    break;
  case which::DEREGISTER_CLIENT_CALL:
    ret = std::make_shared<DeregisterClientCall>();
    break;
  case which::DEREGISTER_CLIENT_RESULT:
    ret = std::make_shared<DeregisterClientResult>();
    break;
  case which::LEADER_REQUEST_CALL:
    ret = std::make_shared<LeaderRequestCall>();
    break;
  case which::LEADER_REQUEST_RESULT:
    ret = std::make_shared<LeaderRequestResult>();
    break;
  default:
    return nullptr;
  }
  ret->read_capnp(reader);
  return ret;
} catch (const kj::Exception& e) {
  log_warning() << "Failed to parse message: " << kj::str(reader).cStr() << ": "
                << e.getDescription().cStr();
  assert(0);
  return nullptr;
} catch (const std::exception& e) {
  /* Any validation failure raised from a per-Rpc read_capnp path
   * for untrusted peer input. Returning nullptr keeps the io thread
   * alive and surfaces e.what() in the log for diagnosability. */
  log_warning() << "Failed to parse message: " << e.what();
  return nullptr;
} catch (...) {
  log_warning() << "Unknown exception when parsing message";
  return nullptr;
}

std::shared_ptr<const craft::Rpc> craft::read_rpc(const ConstBuffer& buf)
try {
  return read_helper<craftp::Rpc, std::shared_ptr<const Rpc>>(
    buf, [](auto& reader) { return read_rpc(reader); });
} catch (const kj::Exception& e) {
  log_warning() << "Failed to read message:" << e.getDescription().cStr();
  assert(0);
  return nullptr;
}

void craft::Rpc::write_buffer(Buffer& buffer) const
{
  BufferOutputStream os { buffer };
  // Default implementation uses craftp::Rpc protocol
  // Derived classes can override for different protocols
  packed_write_helper<craftp::Rpc>(
    os, [this](auto& builder) { write_capnp(builder); });
}

void craft::Rpc::print(std::ostream& os) const
{
  pretty_print_helper<craftp::Rpc>(
    os, [this](auto& builder) { write_capnp(builder); },
    get_json_codec());
}

std::shared_ptr<const craft::Rpc> craft::RpcReader::read(
  const ConstBuffer& buf, MessageFrame::Type message_type) const
{
  LOG_DEBUG_F("rpc_reader")
    << "Reading message of type " << static_cast<int>(message_type);
  if (message_type == MessageFrame::Type::rpc) {
    return read_rpc(buf);
  }
  return nullptr;
}
