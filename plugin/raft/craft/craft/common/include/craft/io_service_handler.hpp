/*
 * Copyright (C) 2025,2026 MariaDB plc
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

#pragma once
#ifndef CRAFT_IO_SERVICE_HANDLER_HPP
#define CRAFT_IO_SERVICE_HANDLER_HPP

#include "clock.hpp"
#include "rpc.hpp"

#include "logger.hpp"

#include "craft/address.hpp"
#include "craft/segment_id.hpp"

#include "protocol.capnp.h"

#include <functional>
#include <initializer_list>
#include <memory> // shared ptr
#include <set>

namespace craft {
// Forward declarations
class IoService;

/** @class Service
 *
 * Services are local communication endpoints for which
 * IoService routes messages.
 */
class Service {
public:
  Service()
    : id_()
    , type_()
    , address_()
    , local_()
    , segment_id_()
  {
  }
  Service(
    const Id& id, const std::string& type, const Address& address, bool local, const SegmentId& segment_id)
    : id_(id)
    , type_(type)
    , address_(address)
    , local_(local)
    , segment_id_(segment_id)
  {
  }

  const Id& id() const { return id_; }
  const std::string& type() const { return type_; }
  const Address& address() const { return address_; }
  const SegmentId& segment_id() const { return segment_id_; }
  bool local() const { return local_; }
  bool operator<(const Service& other) const
  {
    return (id_ < other.id_ || (id_ == other.id_ && type_ < other.type_));
  }

  void write_capnp(craftp::Service::Builder&) const;
  void read_capnp(const craftp::Service::Reader&);

private:
  Id id_;
  std::string type_;
  Address address_;
  bool local_;
  SegmentId segment_id_;
};

std::ostream& operator<<(std::ostream& os, const Service& service);

class ServiceList {
public:
  using ContainerType = std::set<Service>;
  using iterator = ContainerType::iterator;
  using const_iterator = ContainerType::const_iterator;

  ServiceList() = default;
  ServiceList(std::initializer_list<Service> list) : services_{std::move(list)}
  {}

  std::pair<iterator, bool> insert(const Service& service)
  {
    return services_.insert(service);
  }
  void erase(const Service& service) { services_.erase(service); }
  const_iterator begin() const { return services_.begin(); }
  const_iterator end() const { return services_.end(); }
  const_iterator cbegin() const { return services_.cbegin(); }
  const_iterator cend() const { return services_.cend(); }
  const_iterator find(const Service& service) const
  {
    return services_.find(service);
  }
  bool contains(const Service& service) const {
    return services_.count(service) > 0;
  }
  bool empty() const { return services_.empty(); }
  size_t size() const { return services_.size(); }

  void write_capnp(craftp::ServiceList::Builder&) const;
  void read_capnp(const craftp::ServiceList::Reader&);


private:
  ContainerType services_;
};

std::ostream& operator<<(std::ostream& os, const ServiceList&);

/** @class IoServiceConnectionHandler
 *
 * Interface to observe IO service connection states.
 */
class IoServiceConnectionHandler {
public:
  virtual ~IoServiceConnectionHandler() = default;
  /**
   * Called to report an event from IO service.
   *
   * @param event String descrtibing the event.
   */
  virtual void on_event(const std::string& event) = 0;

  /**
   * Called when a new connection is established.
   *
   * @param service_list List of new services provided by the connection.
   */
  virtual void on_connect(const ServiceList& service_list) = 0;

  /**
   * Called when a connection is closed.
   *
   * @param service_list List of services removed by disconnect.
   */
  virtual void on_disconnect(const ServiceList& service_list) = 0;
};

/**
 * @todo This class should not eventually be an interface for
 * any IO service related operations and should be renamed to
 * something else.
 */
class IoServiceHandler {
public:
  IoServiceHandler(IoService& io_service, const Id& self, const char* type_str)
    : io_service_(io_service)
    , self_(self)
    , type_str_(type_str)
  {
  }

  virtual ~IoServiceHandler() { }

  IoService& io_service() { return io_service_; }

  const Id& self() const { return self_; }

  std::string type_str() const { return type_str_; }

  //
  // Helper classes to log error/warning/info from handlers
  // prefixed with "type(id)".
  //
  class log_error : public craft::log_error {
  public:
    log_error(const IoServiceHandler& handler)
      : craft::log_error()
    {
      Logger::get() << handler.type_str_ << "(" << handler.self_ << "): ";
    }
  };

  class log_warning : public craft::log_warning {
  public:
    log_warning(const IoServiceHandler& handler)
      : craft::log_warning()
    {
      Logger::get() << handler.type_str_ << "(" << handler.self_ << "): ";
    }
  };

  class log_info : public craft::log_info {
  public:
    log_info(const IoServiceHandler& handler)
      : craft::log_info()
    {
      Logger::get() << handler.type_str_ << "(" << handler.self_ << "): ";
    }
  };

  class log_debug : public craft::log_debug {
  public:
    log_debug(const IoServiceHandler& handler, const char* prefix = nullptr)
      : craft::log_debug()
    {
      Logger::get() << handler.type_str_ << "(" << handler.self_ << "): ";
      if (prefix) {
        get() << prefix << ": ";
      }
    }
  };

  /**
   * Signature for RPC handler function.
   */
  using rpc_handler_func
    = std::function<void(const std::shared_ptr<const Rpc>&)>;

protected:
  IoService& io_service_;

private:
  IoServiceHandler(const IoServiceHandler&) = delete;
  IoServiceHandler& operator=(const IoServiceHandler&) = delete;
  Id self_;
  std::string type_str_;
};

static inline std::ostream& operator<<(
  std::ostream& os, const std::shared_ptr<IoServiceHandler>& handler)
{
  return (os << handler->type_str() << ": " << handler->self());
}
} // namespace craft

/**
 * Helper macro to produce debug logging from handler.
 */
#define HANDLER_LOG_DEBUG_F(_handler, _filter)                                 \
  if (Logger::level() > Logger::debug) {                                       \
  } else if (! Logger::filter_match(_filter)) {                              \
  } else                                                                       \
    IoServiceHandler::log_debug((_handler), (_filter))

#endif // CRAFT_IO_SERVICE_HANDLER_HPP
