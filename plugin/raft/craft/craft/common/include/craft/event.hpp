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

/** @file event.hpp */

#pragma once
#ifndef CRAFT_EVENT_HPP
#define CRAFT_EVENT_HPP

#include "craft/buffered_output_stream.hpp"
#include "craft/types.hpp"

#include "admin_info.hpp"
#include "client_info.hpp"
#include "server_info.hpp"

#include "craft/buffer.hpp"
#include "craft/certifier.hpp"
#include "craft/clock_source.hpp"
#include "craft/const_buffer.hpp"
#include "craft/pool_alloc.hpp"
#include "craft/rpc_id.hpp"

#include "protocol.capnp.h"

#include <cassert>

#include <capnp/compat/json.h>

#include <map>
#include <set>
#include <vector>

namespace craft {
class CcEvent;
class RequestEvent;
class CheckpointEvent;
class AdminCommandEvent;
class ClientConfigEvent;
class ClientConfigCall;
class UnknownEvent;

class EventVisitor {
public:
  virtual ~EventVisitor() = default;
  virtual void visit(const std::shared_ptr<const CcEvent>&) = 0;
  virtual void visit(const std::shared_ptr<const RequestEvent>&) = 0;
  virtual void visit(const std::shared_ptr<const CheckpointEvent>&) = 0;
  virtual void visit(const std::shared_ptr<const AdminCommandEvent>&) = 0;
  virtual void visit(const std::shared_ptr<const ClientConfigEvent>&) = 0;
  virtual void visit(const std::shared_ptr<const UnknownEvent>&) = 0;
};

/**
 * A helper event visitor class with all visit methods defined
 * as no-ops. Useful in cases where only couple of visit methods
 * need to be implemented and it is safe to ignore most of the
 * event types in that context.
 */
class DefaultEventVisitor : public EventVisitor {
public:
  virtual ~DefaultEventVisitor() override = default;
  virtual void visit(const std::shared_ptr<const CcEvent>&) override { }
  virtual void visit(const std::shared_ptr<const RequestEvent>&) override { }
  virtual void visit(const std::shared_ptr<const CheckpointEvent>&) override { }
  virtual void visit(const std::shared_ptr<const AdminCommandEvent>&) override
  {
  }
  virtual void visit(const std::shared_ptr<const ClientConfigEvent>&) override{ }
  virtual void visit(const std::shared_ptr<const UnknownEvent>&) override { }
};

/**
 */
class ConstrefEventVisitor {
public:
  virtual ~ConstrefEventVisitor() = default;
  virtual void visit(const CcEvent&) { }
  virtual void visit(const RequestEvent&) { }
  virtual void visit(const CheckpointEvent&) { }
  virtual void visit(const AdminCommandEvent&) { }
  virtual void visit(const ClientConfigEvent&) { }
  virtual void visit(const UnknownEvent&) { }
};

/** @class event
 *
 * Base class for log entries. This class will contain event
 * type enumeration and common attributes for all entries.
 * These include type, term, index and rpc_id.
 */
class Event {
public:
  enum type {
    cc,              /** Configuration change */
    request,         /** Client request */
    checkpoint,      /** Checkpoint event */
    leader_stepdown, /** Leader stepdown event */
    admin_command,    /** Admin command event */
    client_config,   /** Client config event. */
    unknown          /** Unknown event type for forward compatibility */
  };
  static const enum type type_max = unknown;

  /**
   * Default constructor.
   */
  Event(enum Event::type type)
    : type_(type)
    , term_()
    , index_()
    , rpc_id_()
  {
  }

  /**
   * Construct Event.
   *
   * @param type Event type.
   * @param term Raft term.
   * @param index Raft index.
   * @param rpc_id RPC Id of the originator of the event.
   */
  Event(enum type type, Term term, Index index, RpcId rpc_id)
    : type_(type)
    , term_(term)
    , index_(index)
    , rpc_id_(rpc_id)
    , created_at_(std::chrono::system_clock::now())
  {
  }

  Event(const Event&) = delete;

  virtual ~Event() = default;

  Event& operator=(const Event&) = delete;

  /** Return event type. */
  enum type type() const { return type_; }

  /** Return event log index. */
  Index index() const { return index_; }

  /** Return event term. */
  Term term() const { return term_; }

  /** Return RPC identifier of the origin of the event. */
  const RpcId& rpc_id() const { return rpc_id_; }

  /** Return event size in memory in bytes. */
  virtual size_t in_mem_size() const = 0;

  /** Comparision is done with event index. */
  bool operator<(const Event& other) const { return (index_ < other.index_); }

  /** Accept a visitor */
  virtual void accept(EventVisitor& v) const = 0;
  virtual void accept(ConstrefEventVisitor& v) const = 0;

  /** Write event to capnp builder. */
  void write_capnp(craftp::Event::Builder&) const;
  /** Read event from capnp reader. */
  void read_capnp(craftp::Event::Reader&);
  /** Print event into ostream. */
  void print(std::ostream& os) const;
  void print(std::ostream& os, ::capnp::JsonCodec& json) const;

  /** Helper method for downcasting. */
  template <class C>
  const C& cast_to() const
  {
    return dynamic_cast<const C&>(*this);
  }

protected:
  /* All concrete classes must implement these methods to
   * write/read the event specific part. Common header is
   * written/read by write_capnp()/read_capnp(). */
  virtual void do_write_capnp(craftp::Event::Builder&) const = 0;
  virtual void do_read_capnp(craftp::Event::Reader&) = 0;
  // Data members are protected to make them visible for
  // derived classes. This is required by serialization
  enum type type_; /** Type code of the event. */
  Term term_;      /** Raft term. */
  Index index_;    /** Raft index. */
  RpcId rpc_id_;   /** RPC Id of the originator of the event. */
  std::chrono::system_clock::time_point
    created_at_; /** Time of creation on leader. */
};

/** @class CertifiedEvent
 *
 * Base class for entries which get certified. These entries
 * will get associated total order sequence number, depends on
 * sequence number, certification result and possible annotation.
 */
class CertifiedEvent : public Event {
public:
  CertifiedEvent(enum Event::type type)
    : Event(type)
    , cert_result_()
    , cert_meta_()
  {
  }

  CertifiedEvent(
    enum Event::type type, Term term, Index index, const RpcId& rpc_id)
    : Event(type, term, index, rpc_id)
    , cert_result_(Certifier::result::none)
    , cert_meta_()
  {
  }

  void cert_result(Certifier::result cert_result)
  {
    assert(!is_certified());
    cert_result_ = cert_result;
  }
  Certifier::result cert_result() const { return cert_result_; }

  /**
   * Set certification result for event.
   *
   * @param cert_result The result of certification.
   * @param cert_meta Certification meta data
   */
  void cert_result(Certifier::result cert_result, const ConstBuffer& cert_meta)
  {
    assert(! is_certified());
    cert_result_ = cert_result;
    cert_meta_.append(cert_meta.data(), cert_meta.size());
  }

  /**
   * Return certification meta data buffer. The caller must
   * ensure that the event was certified by calling
   * is_certified() before this call.
   *
   * @return ConstBuffer containing certification meta data.
   */
  ConstBuffer cert_meta() const
  {
    assert(is_certified());
    return ConstBuffer(cert_meta_);
  }

  bool is_certified() const { return cert_result_ != Certifier::result::none; }
  size_t in_mem_size() const override = 0;

protected:
  Certifier::result cert_result_;
  Buffer cert_meta_;
};

template <class C> craft::CertifiedEvent* get_CertifiedEvent(C* c)
{
  if (c->type() == Event::cc || c->type() == Event::request) {
    return static_cast<craft::CertifiedEvent*>(c);
  }
  return nullptr;
}

template <class C> const craft::CertifiedEvent* get_CertifiedEvent(const C* c)
{
  if (c->type() == Event::cc || c->type() == Event::request) {
    return static_cast<const craft::CertifiedEvent*>(c);
  }
  return nullptr;
}

/** @class CcEvent
 *
 * An event containing configuration change event.
 */
class CcEvent : public CertifiedEvent,
                public std::enable_shared_from_this<CcEvent> {
public:
  /*
   * Role of the configuration change event originator.
   *
   * CC entries with server origin are e.g.
   * - Initial bootstrap
   * - Leader change
   * - Leader stepdown
   * - Server/client/admin eviction
   * CC entries with admin origin are
   * - Register/unregister admin session call from admin module
   * - Register/unregister server call from admin module
   * CC entries with client origin are
   * - Register/unregister client session
   */
  enum class origin_role : uint16_t {
    server = uint16_t(craftp::CcEvent::OriginRole::SERVER),
    admin = uint16_t(craftp::CcEvent::OriginRole::ADMIN),
    client = uint16_t(craftp::CcEvent::OriginRole::CLIENT)
  };
  CcEvent()
    : CertifiedEvent(Event::cc)
    , origin_role_()
    , servers_()
    , admins_()
    , clients_()
    , cluster_meta_{}
  {
  }
  CcEvent(Index index, Term term, const RpcId& rpc_id,
    enum origin_role origin_role, const ServerInfoList& servers,
    const AdminInfoList& admins, const ClientInfoList& clients,
    const Buffer& cluster_meta, const std::string& reason = "")
    : CertifiedEvent(Event::cc, term, index, rpc_id)
    , origin_role_(origin_role)
    , servers_(servers)
    , admins_(admins)
    , clients_(clients)
    , cluster_meta_{cluster_meta}
    , reason_(reason)
  {
  }

  size_t in_mem_size() const override
  {
    return (sizeof(*this) + servers_.size() * sizeof(ServerInfo) +
            admins_.size() * sizeof(AdminInfo) +
            clients_.size() * sizeof(ClientInfo) +
            cluster_meta_.size() + cert_meta_.size() + reason_.size());
  }

  enum origin_role origin_role() const { return origin_role_; }
  const ServerInfoList& servers() const { return servers_; }
  const AdminInfoList& admins() const { return admins_; }
  const ClientInfoList& clients() const { return clients_; }
  const Buffer& cluster_meta() const { return cluster_meta_; }
  void accept(EventVisitor& v) const override { v.visit(shared_from_this()); }

  void accept(ConstrefEventVisitor& v) const override { v.visit(*this); }

private:
  void do_write_capnp(craftp::Event::Builder&) const override;
  void do_read_capnp(craftp::Event::Reader&) override;
  /** Role of the CC event originator. */
  enum origin_role origin_role_;
  /** List of servers in configuration. */
  ServerInfoList servers_;
  /** List of admins in configuration. */
  AdminInfoList admins_;
  /** List of clients in configuration. */
  ClientInfoList clients_;
  /** Cluster meta data, initialized when the first server is bootstrapped. */
  Buffer cluster_meta_;
  /** Reason for the configuration change. */
  std::string reason_;
};

class RequestEvent : public CertifiedEvent,
                     public std::enable_shared_from_this<RequestEvent> {
public:
  // Default ctor
  RequestEvent()
    : CertifiedEvent(Event::request)
    , incarnation_()
    , proximate_server_()
    , is_stub_(false)
    , buffer_()
  {
  }

  // Request ctor
  RequestEvent(Index index, Term term, const RpcId& rpc_id,
    IncarnationId incarnation, const Id& proximate_server,
    const ConstBuffer& request)
    : CertifiedEvent(Event::request, term, index, rpc_id)
    , incarnation_(incarnation)
    , proximate_server_(proximate_server)
    , is_stub_(false)
    , buffer_(request)
  {
  }

  ~RequestEvent() override = default;

  size_t in_mem_size() const override {
    return sizeof(*this) + cert_meta_.size() + buffer_.size();
  }

  IncarnationId incarnation() const { return incarnation_; }

  const Id& proximate_server() const { return proximate_server_; }

  ConstBuffer request() const { return buffer_; }

  void release_buffers()
  { /* todo */
  }

  /** Return clone of event with request part dropped and marked as stub. */
  std::shared_ptr<const RequestEvent> make_stub() const;
  bool is_stub() const { return is_stub_; }

  void accept(EventVisitor& v) const override { v.visit(shared_from_this()); }

  void accept(ConstrefEventVisitor& v) const override { v.visit(*this); }

private:
  void do_write_capnp(craftp::Event::Builder&) const override;
  void do_read_capnp(craftp::Event::Reader&) override;
  // Non-copyable
  RequestEvent(const Event&) = delete;
  RequestEvent& operator=(const Event&) = delete;

  // Incarnation of the Client which originated the request.
  IncarnationId incarnation_;
  // Server closest to the origin of the request.
  Id proximate_server_;
  /* If set to true, the event is a stub carrying meta data only. The
   * request buffer will not be serialized. */
  bool is_stub_;
  Buffer buffer_;
};

static inline const RequestEvent* get_request_event(const Event* event)
{
  if (event->type() == Event::request) {
    return static_cast<const RequestEvent*>(event);
  }
  return nullptr;
}

/** @class CheckpointEvent
 *
 * An event containing a checkpoint of leader server state.
 */
class CheckpointEvent : public Event,
                        public std::enable_shared_from_this<CheckpointEvent> {
public:
  CheckpointEvent()
    : Event(Event::checkpoint)
    , buf_()
  {
  }
  CheckpointEvent(
    Index index, Term term, const RpcId& rpc_id, const Buffer& buf)
    : Event(Event::checkpoint, term, index, rpc_id)
    , buf_(buf)
  {
  }

  size_t in_mem_size() const override { return buf_.size(); }

  const Buffer& buf() const { return buf_; }

  void accept(EventVisitor& v) const override { v.visit(shared_from_this()); }

  void accept(ConstrefEventVisitor& v) const override { v.visit(*this); }

private:
  void do_write_capnp(craftp::Event::Builder&) const override;
  void do_read_capnp(craftp::Event::Reader&) override;
  craft::Buffer buf_;
};

class AdminCommandEvent
  : public Event,
    public std::enable_shared_from_this<AdminCommandEvent> {
public:
  AdminCommandEvent();
  static std::shared_ptr<AdminCommandEvent> make_error(Index index, Term term,
    const RpcId& rpc_id, IncarnationId incarnation,
    craftp::AdminCommandEvent::Error::What, const std::string&);
  static std::shared_ptr<AdminCommandEvent> make_query(Index index, Term term,
    const RpcId& rpc_id, IncarnationId incarnation,
    craftp::AdminCommandEvent::Query::What query);
  static std::shared_ptr<AdminCommandEvent> make_request(Index index, Term term,
    const RpcId& rpc_id, IncarnationId incarnation,
    const ConstBuffer& data);
  ~AdminCommandEvent() override;

  IncarnationId incarnation() const { return incarnation_; }

  struct event_handler {
    virtual ~event_handler() = default;
    virtual void handle_query(craftp::AdminCommandEvent::Query::What) = 0;
    virtual void handle_request(const ConstBuffer& data) = 0;
    virtual void handle_error(craftp::AdminCommandEvent::Error::What) = 0;
  };
  void handle_event(event_handler&) const;

  void accept(EventVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }

  void accept(ConstrefEventVisitor& v) const override { v.visit(*this); }

  size_t in_mem_size() const override
  {
    return sizeof(*this) + event_context_->in_mem_size();
  }

private:
  void do_write_capnp(craftp::Event::Builder&) const override;
  void do_read_capnp(craftp::Event::Reader&) override;
  struct event_context {
    virtual ~event_context() = default;
    virtual void write_capnp(craftp::AdminCommandEvent::Builder&) const = 0;
    virtual void read_capnp(craftp::AdminCommandEvent::Reader&) = 0;
    virtual void handle(event_handler&) const = 0;
    virtual size_t in_mem_size() const = 0;
  };
  struct query_context;
  struct request_context;
  struct error_context;
  struct unknown_context;

  AdminCommandEvent(Index index, Term term, const RpcId& rpc_id, IncarnationId incarnation,
                   std::unique_ptr<event_context> context);

  IncarnationId incarnation_;
  std::unique_ptr<event_context> event_context_;
};

/** @class ClientConfigEvent
 *
 * This class represents a change in Client configuration.
 */
class ClientConfigEvent : public Event,
    public std::enable_shared_from_this<ClientConfigEvent>
{
public:
  /** Default constructor. Constructs stateless ClientConfigEvent
   * which can be initialized by parsing Capnp buffer. */
  ClientConfigEvent();

  /** Construct a ClientConfigEvent.
   * @param index Log index.
   * @param term Current term.
   * @param call ClientConfigCall which generated this event.
   */
  ClientConfigEvent(Index index, Term term, const ClientConfigCall& call);

  /** Make ClientConfigEvent representing desync event.
   * @param index Log index.
   * @param term Current ter.
   * @param count Current value of ClientSession desync counter.
   * @param call ClientConfigCall which generated this event.
   */
  static std::shared_ptr<ClientConfigEvent> make_desync(
    Index index, Term term, int count, const ClientConfigCall& call);

  /** Make ClientConfigEvent representing resync event.
   * @param index Log index.
   * @param term Current ter.
   * @param count Current value of ClientSession desync counter.
   * @param call ClientConfigCall which generated this event.
   */
  static std::shared_ptr<ClientConfigEvent> make_resync(
    Index, Term, int count, const ClientConfigCall&);

  void accept(EventVisitor& v) const override { v.visit(shared_from_this()); }
  void accept(ConstrefEventVisitor& v) const override { v.visit(*this); }
  struct Handler {
    virtual ~Handler() = default;
    virtual void handle_desync(const Id& client_id, int desync_count) = 0;
    virtual void handle_resync(const Id& client_id, int desync_count) = 0;
  };
  void handle(Handler& handler) const;
  IncarnationId incarnation() const { return incarnation_; }
  size_t in_mem_size() const override {
    return (sizeof(*this) + (context_ ? context_->in_mem_size(): 0));
  }

private:

  void do_write_capnp(craftp::Event::Builder&) const override;
  void do_read_capnp(craftp::Event::Reader&) override;
  struct Context {
    virtual ~Context() = default;
    virtual void write_capnp(craftp::ClientConfigEvent::Builder&) const = 0;
    virtual void read_capnp(craftp::ClientConfigEvent::Reader&) = 0;
    virtual void handle(Handler&) = 0;
    virtual size_t in_mem_size() const = 0;
  };
  struct DesyncContext : Context {
    void write_capnp(craftp::ClientConfigEvent::Builder&) const override;
    void read_capnp(craftp::ClientConfigEvent::Reader&) override;
    void handle(Handler&) override;
    size_t in_mem_size() const override { return sizeof(*this); }
    DesyncContext() = default;
    DesyncContext(const Id& id, int c) : client_id{id}, count{c} { }
    Id client_id{};
    int count{0};
  };
  struct ResyncContext : Context {
    void write_capnp(craftp::ClientConfigEvent::Builder&) const override;
    void read_capnp(craftp::ClientConfigEvent::Reader&) override;
    void handle(Handler&) override;
    size_t in_mem_size() const override { return sizeof(*this); }
    ResyncContext() = default;
    ResyncContext(const Id& id, int c) : client_id{id}, count{c} { }
    Id client_id{};
    int count{0};
  };
  struct UnknownContext : Context {
    void write_capnp(craftp::ClientConfigEvent::Builder&) const override;
    void read_capnp(craftp::ClientConfigEvent::Reader&) override;
    void handle(Handler&) override;
    size_t in_mem_size() const override
    {
      return sizeof(*this) + raw_data.size();
    }
    Buffer raw_data;
  };
  static std::unique_ptr<Context> get_context(const ClientConfigCall&);
  std::unique_ptr<Context> context_;
  IncarnationId incarnation_;
};

/** @class UnknownEvent
 *
 * An event containing unknown event type data for forward compatibility.
 * This allows newer versions of the protocol to add new event types that
 * older versions can still store and replicate without understanding.
 */
class UnknownEvent : public Event,
                    public std::enable_shared_from_this<UnknownEvent> {
public:
  /** Default constructor. */
  UnknownEvent();

  /** Get the raw data of the unknown event. */
  const Buffer& raw_data() const { return raw_data_; }

  void accept(EventVisitor& v) const override { v.visit(shared_from_this()); }
  void accept(ConstrefEventVisitor& v) const override { v.visit(*this); }

  size_t in_mem_size() const override {
    return sizeof(*this) + raw_data_.capacity();
  }

private:
  void do_write_capnp(craftp::Event::Builder&) const override;
  void do_read_capnp(craftp::Event::Reader&) override;

  Buffer raw_data_;
};

template <class C, typename... Args> std::shared_ptr<C> make_event(Args... args)
{
  return craft::pool_alloc<C>::allocate_shared(args...);
}

class EventSetCmp {
public:
  bool operator()(const std::shared_ptr<const Event>& left,
    const std::shared_ptr<const Event>& right) const
  {
    return (*left < *right);
  }
};

using EventSet = std::set<std::shared_ptr<const Event>, EventSetCmp>;

static inline std::ostream& operator<<(std::ostream& os, const Event& event)
{
  event.print(os);
  return os;
}

/** Read event object from capnp Reader. */
std::shared_ptr<const Event> read_event(craftp::Event::Reader&);
} // namespace craft

#endif // CRAFT_EVENT_HPP
