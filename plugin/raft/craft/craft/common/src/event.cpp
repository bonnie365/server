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

#include "craft/address.hpp"
#include "craft/client_rpc.hpp"
#include "craft/exception.hpp"
#include "craft/logger.hpp"
#include "runtime_assert.hpp"

#include "craft/capnp_helpers.hpp"

#include <capnp/serialize-packed.h>
#include <capnp/serialize.h>

#include <arpa/inet.h> // htonl
#include <sys/mman.h>  // mmap/munmap

#include <algorithm> // std::replace
#include <mutex>     // std::once_flag, std::call_once

enum craft::Certifier::result read_cert_result(craftp::CertResult result)
{
  using rcr = craftp::CertResult;
  using ccr = craft::Certifier::result;
  switch (result) {
  case rcr::SUCCESS:
    return ccr::success;
  case rcr::CONFLICT:
    return ccr::conflict;
  case rcr::REJECT:
    return ccr::reject;
  case rcr::SKIP:
    return ccr::skip;
  case rcr::NONE:
    return ccr::none;
  }
  assert(0);
  return ccr::none;
}

craftp::CertResult read_cert_result(enum craft::Certifier::result result)
{
  using rcr = craftp::CertResult;
  using ccr = craft::Certifier::result;
  switch (result) {
  case ccr::success:
    return rcr::SUCCESS;
  case ccr::conflict:
    return rcr::CONFLICT;
  case ccr::reject:
    return rcr::REJECT;
  case ccr::skip:
    return rcr::SKIP;
  case ccr::none:
    return rcr::NONE;
  }
  assert(0);
  return rcr::NONE;
}

//
// Capnp serialization
//
void craft::Event::write_capnp(craftp::Event::Builder& builder) const
{
  builder.setTerm(term_.get());
  builder.setIndex(index_.get());
  builder.setSourceId(id_reader(rpc_id_.id()));
  builder.setSourceSeqno(rpc_id_.seqno().get());
  builder.setCreatedAt(std::chrono::duration_cast<std::chrono::nanoseconds>(
                         created_at_.time_since_epoch())
                         .count());
  do_write_capnp(builder);
}

void craft::Event::read_capnp(craftp::Event::Reader& reader)
{
  term_ = reader.getTerm();
  index_ = reader.getIndex();
  rpc_id_ = RpcId { read_id(reader.getSourceId()), reader.getSourceSeqno() };
  created_at_ = std::chrono::system_clock::time_point(
    std::chrono::duration_cast<std::chrono::system_clock::duration>(
      std::chrono::nanoseconds(reader.getCreatedAt())));
  do_read_capnp(reader);
}

/*
 * CC Event
 */

void craft::CcEvent::do_write_capnp(craftp::Event::Builder& root) const
{
  auto cc_event = root.initCcEvent();
  cc_event.setOriginRole(craftp::CcEvent::OriginRole(origin_role_));
  auto admins = cc_event.initAdmins(static_cast<capnp::uint>(admins_.size()));
  craft::write_capnp(admins_, admins);
  auto clients
    = cc_event.initClients(static_cast<capnp::uint>(clients_.size()));
  craft::write_capnp(clients_, clients);
  auto servers
    = cc_event.initServers(static_cast<capnp::uint>(servers_.size()));
  craft::write_capnp(servers_, servers);
  cc_event.setCertResult(read_cert_result(cert_result_));
  if (! cert_meta_.empty()) {
    cc_event.setCertMeta(data_reader(cert_meta_));
  }
  if (! cluster_meta_.empty()) {
    cc_event.setClusterMeta(data_reader(cluster_meta_));
  }
  if (! reason_.empty()) {
    cc_event.setReason(reason_);
  }
}

void craft::CcEvent::do_read_capnp(craftp::Event::Reader& root)
{
  auto reader = root.getCcEvent();
  origin_role_ = static_cast<enum origin_role>(reader.getOriginRole());
  auto admins = reader.getAdmins();
  admins_ = craft::read_capnp(admins);
  auto clients = reader.getClients();
  clients_ = craft::read_capnp(clients);
  auto servers = reader.getServers();
  servers_ = craft::read_capnp(servers);
  cert_result_ = read_cert_result(reader.getCertResult());
  if (reader.hasCertMeta()) {
    cert_meta_ = read_data(reader.getCertMeta());
  }
  if (reader.hasClusterMeta()) {
    cluster_meta_ = read_data(reader.getClusterMeta());
  }
  if (reader.hasReason()) {
    reason_ = reader.getReason();
  }
}

/*
 * Request Event
 */

std::shared_ptr<const craft::RequestEvent>
craft::RequestEvent::make_stub() const
{
  auto ret = std::make_shared<RequestEvent>(
    index_, term_, rpc_id_, incarnation_, proximate_server_, ConstBuffer{});
  ret->cert_result(cert_result_, cert_meta_);
  ret->is_stub_ = true;
  return ret;
}

void craft::RequestEvent::do_write_capnp(craftp::Event::Builder& root) const
{
  auto builder = root.initRequestEvent();
  builder.setIncarnation(incarnation_.get());
  if (! proximate_server_.is_nil()) {
    builder.setProximateServer(id_reader(proximate_server_));
  }
  builder.setCertResult(read_cert_result(cert_result_));
  if (! cert_meta_.empty()) {
    builder.setCertMeta(data_reader(cert_meta_));
  }
  builder.setIsStub(is_stub_);
  if (! request().empty()) {
    builder.setRequest(data_reader(request()));
  }
}

void craft::RequestEvent::do_read_capnp(craftp::Event::Reader& root)
{
  auto reader = root.getRequestEvent();
  incarnation_ = IncarnationId { reader.getIncarnation() };
  if (reader.hasProximateServer()) {
    proximate_server_ = read_id(reader.getProximateServer());
  }
  cert_result_ = read_cert_result(reader.getCertResult());
  if (reader.hasCertMeta()) {
    cert_meta_ = read_data(reader.getCertMeta());
  }
  is_stub_ = reader.getIsStub();
  if (reader.hasRequest()) {
    buffer_ = read_data(reader.getRequest());
  }
}

/*
 * Checkpoint event
 */

void craft::CheckpointEvent::do_write_capnp(craftp::Event::Builder& root) const
{
  auto builder = root.initCheckpointEvent();
  builder.setCheckpoint(data_reader(buf_));
}

void craft::CheckpointEvent::do_read_capnp(craftp::Event::Reader& root)
{
  auto reader = root.getCheckpointEvent().getCheckpoint();
  buf_ = read_data(reader);
}

/*
 * Admin command event
 */

struct craft::AdminCommandEvent::query_context : event_context {
  void write_capnp(craftp::AdminCommandEvent::Builder& root) const override
  {
    auto builder = root.initQuery();
    builder.setWhat(query);
  }
  void read_capnp(craftp::AdminCommandEvent::Reader& root) override
  {
    auto reader = root.getQuery();
    query = reader.getWhat();
  }
  void handle(event_handler& handler) const override
  {
    handler.handle_query(query);
  }
  size_t in_mem_size() const override { return sizeof(*this); }
  query_context() = default;
  query_context(craftp::AdminCommandEvent::Query::What q)
  : query{q}
  {
  }
  craftp::AdminCommandEvent::Query::What query;
};

struct craft::AdminCommandEvent::request_context : event_context {
  void write_capnp(craftp::AdminCommandEvent::Builder& root) const override
  {
    auto builder = root.initRequest();
    builder.setRequest(data_reader(data));
  }
  void read_capnp(craftp::AdminCommandEvent::Reader& root) override
  {
    auto reader = root.getRequest();
    data = read_data(reader.getRequest());
  }
  void handle(event_handler& handler) const override
  {
    handler.handle_request(data);
  }
  size_t in_mem_size() const override
  {
    return sizeof(*this) + data.size();
  }
  request_context() = default;
  request_context(const ConstBuffer& d)
    : data { d }
  {
  }
  Buffer data;
};

struct craft::AdminCommandEvent::error_context : event_context {
  void write_capnp(craftp::AdminCommandEvent::Builder& root) const override
  {
    auto builder = root.initError();
    builder.setWhat(what);
    builder.setError(error);
  }
  void read_capnp(craftp::AdminCommandEvent::Reader& root) override
  {
    auto reader = root.getError();
    what = reader.getWhat();
    error = reader.getError();
  }
  void handle(event_handler& handler) const override
  {
    handler.handle_error(what);
  }
  size_t in_mem_size() const override { return sizeof(*this) + error.size(); }
  error_context() = default;
  error_context(craftp::AdminCommandEvent::Error::What w, const std::string& e)
    : what { w }, error { e }
  {
  }
  craftp::AdminCommandEvent::Error::What what;
  std::string error;
};

struct craft::AdminCommandEvent::unknown_context : event_context {
  /* Forward-compat passthrough context.
   *
   * Two read cases reach this struct, with different fidelity:
   *
   * 1. The wire payload uses the explicit `unknown :Data` arm
   *    (Which::UNKNOWN). The writer chose passthrough deliberately;
   *    the bytes carried in that arm are copied into raw_data and
   *    re-emitted verbatim by write_capnp.
   *
   * 2. The wire payload uses an arm whose ordinal this binary does
   *    not know (a newer writer added a typed arm @N). capnp's
   *    typed accessors cannot recover the bytes of an arm we have
   *    no schema for; raw_data stays empty and write_capnp will
   *    re-emit the `unknown` arm with no payload. The carrier
   *    AdminCommandEvent (index, term, incarnation, etc.) is still
   *    preserved by the outer reader, so the Raft log entry stays
   *    intact and applying the event is a no-op; only the inner
   *    arm bytes are lost on re-emit.
   *
   * The caller logs a one-shot warning when case 2 happens, so the
   * payload loss is visible in logs.
   */
  void write_capnp(craftp::AdminCommandEvent::Builder& root) const override
  {
    root.setUnknown(data_reader(raw_data));
  }
  void read_capnp(craftp::AdminCommandEvent::Reader& root) override
  {
    if (root.which() == craftp::AdminCommandEvent::Which::UNKNOWN) {
      raw_data = read_data(root.getUnknown());
    }
  }
  void handle(event_handler&) const override
  {
    /* Unknown sub-event cannot be dispatched. The event was logged and
     * replicated for log consistency; applying it is a no-op. */
  }
  size_t in_mem_size() const override
  {
    return sizeof(*this) + raw_data.size();
  }
  unknown_context() = default;
  Buffer raw_data;
};

craft::AdminCommandEvent::AdminCommandEvent()
  : Event { Event::admin_command }
  , incarnation_ {}
  , event_context_ {}
{
}

craft::AdminCommandEvent::AdminCommandEvent(Index index, Term term,
  const RpcId& rpc_id, IncarnationId incarnation,
  std::unique_ptr<event_context> context)
  : Event { Event::admin_command, term, index, rpc_id }
  , incarnation_ { incarnation }
  , event_context_ { std::move(context) }
{
}

std::shared_ptr<craft::AdminCommandEvent> craft::AdminCommandEvent::make_error(
  Index index, Term term, const RpcId& rpc_id, IncarnationId incarnation,
  craftp::AdminCommandEvent::Error::What what, const std::string& error)
{
  auto event = std::shared_ptr<AdminCommandEvent>(new AdminCommandEvent(index,
    term, rpc_id, incarnation, std::make_unique<error_context>(what, error)));
  return event;
}

std::shared_ptr<craft::AdminCommandEvent> craft::AdminCommandEvent::make_query(
  Index index, Term term, const RpcId& rpc_id, IncarnationId incarnation,
  craftp::AdminCommandEvent::Query::What query)
{
  auto event = std::shared_ptr<AdminCommandEvent>(new AdminCommandEvent(
    index, term, rpc_id, incarnation, std::make_unique<query_context>(query)));
  return event;
}

std::shared_ptr<craft::AdminCommandEvent>
craft::AdminCommandEvent::make_request(Index index, Term term,
  const RpcId& rpc_id, IncarnationId incarnation, const ConstBuffer& data)
{
  auto event = std::shared_ptr<AdminCommandEvent>(new AdminCommandEvent(
    index, term, rpc_id, incarnation, std::make_unique<request_context>(data)));
  return event;
}

craft::AdminCommandEvent::~AdminCommandEvent() = default;

void craft::AdminCommandEvent::handle_event(event_handler& handler) const
{
  event_context_->handle(handler);
}

void craft::AdminCommandEvent::do_write_capnp(
  craftp::Event::Builder& root) const
{
  auto builder = root.initAdminCommandEvent();
  builder.setIncarnation(incarnation_.get());
  event_context_->write_capnp(builder);
}

void craft::AdminCommandEvent::do_read_capnp(craftp::Event::Reader& root)
{
  auto reader = root.getAdminCommandEvent();
  incarnation_ = IncarnationId { reader.getIncarnation() };
  using which = craftp::AdminCommandEvent::Which;
  switch (reader.which()) {
  case which::QUERY:
    event_context_.reset(new query_context);
    break;
  case which::REQUEST:
    event_context_.reset(new request_context);
    break;
  case which::ERROR:
    event_context_.reset(new error_context);
    break;
  case which::UNKNOWN:
    /* Explicit forward-compat passthrough from the writer. */
    event_context_.reset(new unknown_context);
    break;
  default: {
    /* Discriminant from a newer writer that this binary does not know. */
    static std::once_flag warn_once;
    std::call_once(warn_once, [&] {
      log_warning() << "AdminCommandEvent: unrecognized union member: "
                    << static_cast<int>(reader.which());
    });
    event_context_.reset(new unknown_context);
    break;
  }
  }
  event_context_->read_capnp(reader);
}

/*
 * Client config event
 */

void craft::ClientConfigEvent::DesyncContext::write_capnp(
  craftp::ClientConfigEvent::Builder& root) const
{
  auto builder = root.initDesync();
  builder.setClientId(id_reader(client_id));
  builder.setCount(count);
}

void craft::ClientConfigEvent::DesyncContext::read_capnp(
  craftp::ClientConfigEvent::Reader& root)
{
  auto reader = root.getDesync();
  client_id = read_id(reader.getClientId());
  count = reader.getCount();
}

void craft::ClientConfigEvent::DesyncContext::handle(Handler& handler)
{
  handler.handle_desync(client_id, count);
}

void craft::ClientConfigEvent::ResyncContext::write_capnp(
  craftp::ClientConfigEvent::Builder& root) const
{
  auto builder = root.initResync();
  builder.setClientId(id_reader(client_id));
  builder.setCount(count);
}

void craft::ClientConfigEvent::ResyncContext::read_capnp(
  craftp::ClientConfigEvent::Reader& root)
{
  auto reader = root.getResync();
  client_id = read_id(reader.getClientId());
  count = reader.getCount();
}


void craft::ClientConfigEvent::ResyncContext::handle(Handler& handler)
{
  handler.handle_resync(client_id, count);
}

/* Forward-compat passthrough context for ClientConfigEvent.
 *
 * Behaves identically to AdminCommandEvent::unknown_context — see the
 * commentary on that struct for the two read cases and what each
 * preserves vs. drops on re-emit.
 */
void craft::ClientConfigEvent::UnknownContext::write_capnp(
  craftp::ClientConfigEvent::Builder& root) const
{
  root.setUnknown(data_reader(raw_data));
}

void craft::ClientConfigEvent::UnknownContext::read_capnp(
  craftp::ClientConfigEvent::Reader& root)
{
  if (root.which() == craftp::ClientConfigEvent::Which::UNKNOWN) {
    raw_data = read_data(root.getUnknown());
  }
}

void craft::ClientConfigEvent::UnknownContext::handle(Handler&)
{
  /* Unknown sub-event cannot be dispatched. The event was logged and
   * replicated for log consistency; applying it is a no-op. */
}

std::shared_ptr<craft::ClientConfigEvent> craft::ClientConfigEvent::make_desync(
  Index index, Term term, int count, const ClientConfigCall& call)
{
  auto event = std::make_shared<ClientConfigEvent>(index, term, call);
  event->context_ = std::make_unique<DesyncContext>(call.id(), count);
  return event;
}

std::shared_ptr<craft::ClientConfigEvent> craft::ClientConfigEvent::make_resync(
  Index index, Term term, int count, const ClientConfigCall& call)
{
  auto event = std::make_shared<ClientConfigEvent>(index, term, call);
  event->context_ = std::make_unique<ResyncContext>(call.id(), count);
  return event;
}

craft::ClientConfigEvent::ClientConfigEvent()
  : Event { Event::client_config }
{
}

craft::ClientConfigEvent::ClientConfigEvent(
  Index index, Term term,  const ClientConfigCall& call)
  : Event { Event::client_config, term, index, call.rpc_id() }
  , context_{}
  , incarnation_{call.incarnation()}
{
}

void craft::ClientConfigEvent::handle(Handler& handler) const
{
  if (!context_) {
    std::ostringstream os;
    os << "ClientConfigEvent has no context";
    throw InvalidArgument(os.str());
  }
  context_->handle(handler);
}

void craft::ClientConfigEvent::do_write_capnp(
  craftp::Event::Builder& root) const
{
  auto builder = root.initClientConfigEvent();
  builder.setIncarnation(incarnation_.get());
  if (!context_) {
    CRAFT_RUNTIME_ERROR("No context for ClientConfigEvent");
  }
  context_->write_capnp(builder);
}

void craft::ClientConfigEvent::do_read_capnp(
  craftp::Event::Reader& root)
{
  auto reader = root.getClientConfigEvent();
  incarnation_ = IncarnationId{reader.getIncarnation()};
  using Which = craftp::ClientConfigEvent::Which;
  switch (reader.which()) {
  case Which::DESYNC:
    context_.reset(new DesyncContext);
    break;
  case Which::RESYNC:
    context_.reset(new ResyncContext);
    break;
  case Which::UNKNOWN:
    /* Explicit forward-compat passthrough from the writer. */
    context_.reset(new UnknownContext);
    break;
  default: {
    /* Discriminant from a newer writer that this binary does not know. */
    static std::once_flag warn_once;
    std::call_once(warn_once, [&] {
      log_warning() << "ClientConfigEvent: unrecognized union member: "
                    << static_cast<int>(reader.which());
    });
    context_.reset(new UnknownContext);
    break;
  }
  }
  context_->read_capnp(reader);
}

/*
 * Unknown event
 */

craft::UnknownEvent::UnknownEvent()
  : Event { Event::unknown }
  , raw_data_()
{
}

void craft::UnknownEvent::do_write_capnp(
  craftp::Event::Builder& root) const
{
  root.setUnknownEvent(craft::data_reader(raw_data_));
}

void craft::UnknownEvent::do_read_capnp(
  craftp::Event::Reader& root)
{
  auto reader = root.getUnknownEvent();
  raw_data_ = craft::read_data(reader);
}

/*
 * Helpers
 */
std::shared_ptr<const craft::Event> craft::read_event(
  craftp::Event::Reader& reader)
try {
  using which = craftp::Event::Which;
  std::shared_ptr<Event> ret;
  switch (reader.which()) {
  case which::CC_EVENT:
    ret = make_event<CcEvent>();
    break;
  case which::REQUEST_EVENT:
    ret = make_event<RequestEvent>();
    break;
  case which::CHECKPOINT_EVENT:
    ret = make_event<CheckpointEvent>();
    break;
  case which::ADMIN_COMMAND_EVENT:
    ret = make_event<AdminCommandEvent>();
    break;
  case which::CLIENT_CONFIG_EVENT:
    ret = make_event<ClientConfigEvent>();
    break;
  case which::UNKNOWN_EVENT:
    ret = make_event<UnknownEvent>();
    break;
  default:
    /* Unknown union discriminant from a newer writer. Return nullptr so
     * the caller can decide how to react; the schema's named
     * `unknownEvent` field handles intentional passthrough. */
    log_warning() << "Unknown event discriminant: "
                  << static_cast<int>(reader.which());
    return nullptr;
  }
  ret->read_capnp(reader);
  return ret;
} catch (const kj::Exception& e) {
  log_warning() << "Failed to parse event: " << kj::str(reader).cStr() << ": "
                << e.getDescription().cStr();
  return nullptr;
}

void craft::Event::print(std::ostream& os) const
{
  pretty_print_helper<craftp::Event>(
    os, [this](auto& builder) { write_capnp(builder); },
    get_json_codec());
}

void craft::Event::print(std::ostream& os, ::capnp::JsonCodec& json) const
{
  pretty_print_helper<craftp::Event>(
    os, [this](auto& builder) { write_capnp(builder); }, json);
}
