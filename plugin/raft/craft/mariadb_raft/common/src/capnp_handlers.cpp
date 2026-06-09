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

#include "mraft/capnp_handlers.hpp"

#include "mraft_protocol.capnp.h"

#include "mraft/capnp_helpers.hpp"
#include "craft/capnp_handlers.hpp"

#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
#include <capnp/pointer-helpers.h>

#include <kj/exception.h>

#include <sstream>
#include <iomanip>

namespace {

// Render a Data field that carries a nested capnp message as JSON without
// ever throwing. A JSON/log dump must not crash the node on an empty or
// malformed blob: these handlers run on the raft-server IO service thread,
// where an uncaught exception kills the thread and brings the whole node
// down (e.g. an unparseable ClientInfo.appMeta in a logged CcEvent). An
// empty blob renders as null; an undecodable one renders as a diagnostic
// string instead of the decoded struct.
template <class Capnp>
void encode_nested_message(::capnp::JsonCodec &json,
                           ::capnp::Data::Reader input,
                           ::capnp::JsonValue::Builder output)
{
  if (input.size() == 0)
  {
    output.setNull();
    return;
  }
  try
  {
    mraft::handle_helper<Capnp>(
        craft::ConstBuffer{reinterpret_cast<const craft::Byte *>(&input[0]),
                            input.size()},
        [&output, &json](const auto &reader) { json.encode(reader, output); });
  }
  catch (const kj::Exception &e)
  {
    std::ostringstream oss;
    oss << "<undecodable " << input.size()
        << "B: " << e.getDescription().cStr() << ">";
    output.setString(oss.str());
  }
}

struct ClusterMetaHandler : public ::capnp::JsonCodec::Handler<::capnp::Data>
{
public:
  void encode(const ::capnp::JsonCodec& /*codec*/, ::capnp::Data::Reader input,
              ::capnp::JsonValue::Builder output) const override
  {
    encode_nested_message<mraftp::ClusterMeta>(json, input, output);
  }
  ::capnp::Orphan<::capnp::Data>
  decode(const ::capnp::JsonCodec& /*codec*/, ::capnp::JsonValue::Reader,
         ::capnp::Orphanage /*orphanage*/) const override
  {
    throw craft::NotImplementedError{};
  }
  ::capnp::JsonCodec &json;
  ClusterMetaHandler(::capnp::JsonCodec &j) : json(j) {}
};
static std::unique_ptr<ClusterMetaHandler> cluster_meta_handler;


struct AppMetaHandler : public ::capnp::JsonCodec::Handler<::capnp::Data>
{
public:
  void encode(const ::capnp::JsonCodec& /*codec*/, ::capnp::Data::Reader input,
              ::capnp::JsonValue::Builder output) const override
  {
    encode_nested_message<mraftp::AppMeta>(json, input, output);
  }
  ::capnp::Orphan<::capnp::Data>
  decode(const ::capnp::JsonCodec& /*codec*/, ::capnp::JsonValue::Reader,
         ::capnp::Orphanage /*orphanage*/) const override
  {
    throw craft::NotImplementedError{};
  }
  ::capnp::JsonCodec &json;
  AppMetaHandler(::capnp::JsonCodec &j) : json(j) {}
};
static std::unique_ptr<AppMetaHandler> app_meta_handler;

struct CertMetaHandler : public ::capnp::JsonCodec::Handler<::capnp::Data>
{
public:
  void encode(const ::capnp::JsonCodec& /*codec*/, ::capnp::Data::Reader input,
              ::capnp::JsonValue::Builder output) const override
  {
    // cert_meta is written wrapped in a CertResult union (CertMeta::write /
    // VoteResult::write), so it must be decoded as CertResult, not as a bare
    // CertMeta -- otherwise reading CertMeta.annot lands on the union's
    // struct pointer ("non-list pointer where text was expected").
    encode_nested_message<mraftp::CertResult>(json, input, output);
  }
  ::capnp::Orphan<::capnp::Data>
  decode(const ::capnp::JsonCodec& /*codec*/, ::capnp::JsonValue::Reader,
         ::capnp::Orphanage /*orphanage*/) const override
  {
    throw craft::NotImplementedError{};
  }
  ::capnp::JsonCodec &json;
  CertMetaHandler(::capnp::JsonCodec &j) : json(j) {}
};
static std::unique_ptr<CertMetaHandler> cert_meta_handler;


struct DataHandler : public ::capnp::JsonCodec::Handler<::capnp::Data>
{
public:
  void encode(const ::capnp::JsonCodec& /*codec*/, ::capnp::Data::Reader input,
              ::capnp::JsonValue::Builder output) const override
  {
    // Print as printable characters or dots
    std::ostringstream oss;
    for (size_t i= 0; i < input.size(); ++i)
    {
      if (::isprint(input[i]))
      {
        oss << input[i];
      }
      else
      {
        oss << '.';
      }
    }
    output.setString(oss.str());
  }
  ::capnp::Orphan<::capnp::Data>
  decode(const ::capnp::JsonCodec& /*codec*/, ::capnp::JsonValue::Reader,
         ::capnp::Orphanage /*orphanage*/) const override
  {
    throw craft::NotImplementedError{};
  }
} data_handler;

struct KeyNodePathHandler : public ::capnp::JsonCodec::Handler<::capnp::Data>
{
public:
  void encode(const ::capnp::JsonCodec& /*codec*/, ::capnp::Data::Reader input,
              ::capnp::JsonValue::Builder output) const override
  {
    std::ostringstream oss;
    bool isprint= true;
    for (size_t i= 0; i < input.size(); ++i)
    {
      if (!::isprint(input[i]))
      {
        isprint= false;
        break;
      }
    }
    if (isprint) // Database or table
    {
      for (size_t i= 0; i < input.size(); ++i)
      {
        oss << input[i];
      }
    }
    else // Probably row
    {
      // Print index number separately
      oss << static_cast<int>(input[0]) << " ";
      for (size_t i= 1; i < input.size(); ++i)
      {
        oss << std::setfill('0') << std::setw(2) << std::hex
            << static_cast<int>(input[i]);
      }
    }
    output.setString(oss.str());
  }
  ::capnp::Orphan<::capnp::Data>
  decode(const ::capnp::JsonCodec& /*codec*/, ::capnp::JsonValue::Reader,
         ::capnp::Orphanage /*orphanage*/) const override
  {
    throw craft::NotImplementedError{};
  }
} key_node_path_handler;

struct RequestHandler : public ::capnp::JsonCodec::Handler<::capnp::Data>
{
public:
  void encode(const ::capnp::JsonCodec& /*codec*/, ::capnp::Data::Reader input,
              ::capnp::JsonValue::Builder output) const override
  {
    encode_nested_message<mraftp::ReadOrWriteSet>(json, input, output);
  }
  ::capnp::Orphan<::capnp::Data>
  decode(const ::capnp::JsonCodec& /*codec*/, ::capnp::JsonValue::Reader,
         ::capnp::Orphanage /*orphanage*/) const override
  {
    throw craft::NotImplementedError{};
  }
  ::capnp::JsonCodec &json;
  RequestHandler(::capnp::JsonCodec &j) : json(j) {}
};

static std::unique_ptr<RequestHandler> request_handler;

} /* namespace */

void mraft::init_capnp_field_handlers()
{
  static int once = false;
  if (once) return;
  once = true;

  // Initialize craft common handlers first
  craft::init_capnp_handlers();

  auto &json= craft::get_json_codec();
  cluster_meta_handler= std::make_unique<ClusterMetaHandler>(json);
  app_meta_handler= std::make_unique<AppMetaHandler>(json);
  cert_meta_handler= std::make_unique<CertMetaHandler>(json);
  request_handler= std::make_unique<RequestHandler>(json);
  using namespace craft;
  add_capnp_field_handler<craftp::CcEvent>(json, "clusterMeta",
                                           *cluster_meta_handler);
  add_capnp_field_handler<mraftp::ClusterMeta>(json, "clusterId", get_id_handler());
  add_capnp_field_handler<craftp::ClientInfo>(json, "appMeta",
                                              *app_meta_handler);
  // Moved under server
  // add_capnp_field_handler<craftp::ClientSession>(json, "appMeta",
  //                                            *app_meta_handler);
  add_capnp_field_handler<craftp::CcEvent>(json, "certMeta",
                                           *cert_meta_handler);
  add_capnp_field_handler<craftp::RequestEvent>(json, "certMeta",
                                                *cert_meta_handler);
  add_capnp_field_handler<craftp::RequestEvent>(json, "request",
                                                *request_handler);
  add_capnp_field_handler<craftp::ClientRequestCall>(json, "request",
                                                     *request_handler);
  add_capnp_field_handler<mraftp::WriteSet>(json, "data", data_handler);
  add_capnp_field_handler<mraftp::KeySetNode>(json, "path",
                                           key_node_path_handler);
  add_capnp_field_handler<mraftp::NboBeginData>(json, "data", data_handler);
  add_capnp_field_handler<mraftp::XaData>(json, "xaOriginNodeId",
                                           get_id_handler());
}

const ::capnp::JsonCodec::Handler<::capnp::Data>& mraft::get_cluster_meta_handler()
{
  return *cluster_meta_handler;
}
