/*
 * Copyright (C) 2025, 2026 MariaDB plc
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

#ifndef CRAFT_IO_SERVICE_HPP
#define CRAFT_IO_SERVICE_HPP

/** @file io_service.hpp
 *
 * IO service provides interface for timer management and
 * network connectivity.
 *
 * Unreliable connections:
 *
 * Networking service implementation is required to be best effort only:
 * Messages may be lost, reordered or duplicated.
 *
 * All of the upper layers which use IO service for messaging must
 * implement duplicate elimination, resending or lost messages
 * and dealing with reordered message.
 *
 * Point to point connections:
 *
 * Reliable stream connections which provide the same guarantees
 * as TCP connections.
 */

#include "clock.hpp"
#include "io_service_handler.hpp"
#include "rpc.hpp"

#include "craft/address.hpp"
#include "craft/buffer.hpp"
#include "craft/clock_source.hpp"
#include "craft/compiler.hpp"
#include "craft/const_buffer.hpp"
#include "craft/error_code.hpp"
#include "craft/streambuf.hpp"

#include <boost/container/flat_set.hpp>
#include <boost/container/small_vector.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace craft {

class IoServiceConnectionPolicy;

class IoService {
public:
  IoService() = default;
  IoService(const IoService&) = delete;
  IoService& operator=(const IoService&) = delete;
  virtual ~IoService() = default;
  /**
   * Register connection handler.
   */
  virtual void register_handler(
    const std::shared_ptr<IoServiceConnectionHandler>&)
    = 0;
  virtual void unregister_handler(
    const std::shared_ptr<IoServiceConnectionHandler>&)
    = 0;

  /**
   * Register RPC message handler. Given ID is used to route
   * RPC messages with givent type to provider handler.
   *
   */
  virtual void register_handler(
    const Id& id, Rpc::type_id type, IoServiceHandler::rpc_handler_func fn)
    = 0;

  /**
   * Deregister RPC message handler.
   */
  virtual void deregister_handler(const Id& id, Rpc::type_id type) = 0;

  /**
   * Register RPC target.
   *
   * This method registers the RPC target into IO service and
   * makes it visible to other IO services in the system.
   */
  virtual void register_target(const Id& id, const std::string& type) = 0;

  /**
   * Deregister a target previously registered with register_target().
   */
  virtual void deregister_target(const Id& id, const std::string& type) = 0;

  /**
   * Listen to network.
   *
   * @param address.
   */
  virtual void listen(const Address& address) = 0;

  /**
   * Return a listen address string.
   */
  virtual Address listen_address() const = 0;

  /**
   * Close acceptorp.
   */
  virtual void close() = 0;

  /**
   * Return codes for cluster_connect.
   */
  enum class cluster_connect_result {
    /** Connect operation was started successfully. */
    success,
    /** The connection already existed. */
    already_connected,
    /** No address/invalid address given. */
    invalid_address,
    /** Unknown error */
    unknown
  };
  /**
   * Connect to other instance of IoService. Connect with the
   * same id can be done several times. The underlying implementation
   * should guarantee that there exists only one connection to
   * given id at the time.
   *
   * The implementation should return immediately and should throw
   * no exceptions. The caller should observe connection notifications
   * (see IoService_handler.hpp) and retry if the connection does
   * not become established or a disconnect event is emitted.
   *
   * The connection created using this method is best effor only,
   * the order of messages is not guaranteed and messages may
   * be lost. The connection may be shared with other objects.
   *
   * @param id Peer identifier to be associated with the connection.
   * @param address Peer address given in <ip or hostname>:<port>.
   *
   * @return cluster_connect_result
   */
  virtual cluster_connect_result cluster_connect(
    const Id& id, const Address& address)
    = 0;

  /**
   * Disconnect from the cluster. Close all open cluster connections.
   * Connections which have opened with async_connect() will remain
   * open.
   */
  virtual void cluster_disconnect() = 0;
  /**
   * Connection handle for point-to-point connections.
   */
  class connection_handle {
  public:
    /**
     * Destructor.
     */
    virtual ~connection_handle() = default;

    using completion_handler_type = std::function<size_t(error_code, size_t)>;
    /**
     * Handler type for async read and async write operations.
     */
    using handler_type = std::function<void(error_code, size_t)>;

    /**
     * Start async read operation.
     */
    virtual void async_read(Streambuf& buf,
      completion_handler_type completion_handler, handler_type read_handler)
      = 0;

    /**
     * Start async read operation to read data into buffer until
     * it contains a specified delimiter.
     */
    virtual void async_read_until(
      Streambuf& buf, char delim, handler_type read_handler)
      = 0;

    /**
     * Start async write operation. The passed completion_handler
     * will be called once the write operation completes or an
     * error occurs. The lifetime of the buffer must exceed the
     * async write operation.
     */
    virtual void async_write(
      const ConstBuffer& buf, handler_type completion_handler)
      = 0;

    /**
     * Cancel all pending IO operations.
     */
    virtual void cancel() = 0;
  };

  /**
   * Async connection completion handler type definition.
   */
  using async_connect_completion_handler_type = std::function<void(
    error_code, std::shared_ptr<IoService::connection_handle>)>;

  /**
   * Initiate a connection to service point in given address.
   * The completion handler is called when the connection operation
   * completes. If the connection is created successfully, a
   * connection_handler is passed as argument for completion_handler.
   * The caller will own the connection_handler.
   *
   * The connection which is created using this method is point to
   * point, reliable stream connection and is not shared by the
   * other objects.
   */
  virtual void async_connect(const Address& address,
    async_connect_completion_handler_type completion_handler)
    = 0;

  /**
   * Async resolve handler type definition.
   */
  using async_resolve_handler_type
    = std::function<void(error_code, std::vector<Address>)>;

  /**
   * Initiate asynchronous resolution of a given address to a list
   * of entries with the port number provided.
   * The handler is called when the resolution operation completes.
   */
  virtual void async_resolve(const std::string& address, unsigned short port,
    async_resolve_handler_type handler)
    = 0;

  using rest_handler_type = std::function<void(
    std::shared_ptr<IoService::connection_handle>, const std::string& query)>;
  /**
   * Register rest path.
   *
   * @param Path for the rest service.
   * @param handler Handler function for the rest calls.
   */
  virtual void register_rest(const std::string& path, rest_handler_type handler)
    = 0;

  /**
   * Deregister rest path.
   */
  virtual void deregister_rest(const std::string& path) = 0;

  // Close connection
  virtual void close(const Id&) = 0;

  // Send RPC
  virtual void send(const std::shared_ptr<const Rpc>& rpc, const Id& id) = 0;
  using broadcast_group = boost::container::flat_set<Id>;
  virtual void broadcast(
    const std::shared_ptr<const Rpc>& rpc, const broadcast_group& targets)
    = 0;
  virtual void relayed_broadcast(
    const craft::MessageFrame::Type& type,
    const std::shared_ptr<const Buffer>& buf,
    const IoService::broadcast_group& relay_targets)
    = 0;
  /**
   * Broadcast RPC to all targets given target type.
   *
   * @param rpc RPC to broadcast.
   * @param target_type Target type to broadcast to.
   */
  virtual void broadcast_to_target_type(const std::shared_ptr<const Rpc>& rpc
    [[maybe_unused]],
    const std::string& target_type [[maybe_unused]])
  {
  }
  /**
   * Post a function object for execution.
   *
   * The function object will be called from the IoService thread
   * context, or if the IoService is stopped, from unspecified
   * context with ec set to operation_canceled.
   *
   * The IO service must be running when the call is made to get
   * the function scheduled for execution.
   *
   * @return True if the function object was scheduled for execution,
   *         otherwise false.
   */
  virtual bool post(std::function<void(const craft::error_code& ec)>) = 0;

  /**
   * Deadline timer type.
   *
   * Not copy-constructble or copy-assignable. Allows move construction
   * and move assignment.
   */
  class deadline_timer {
  public:
    /**
     * Default constructor for dealine timer.
     */
    deadline_timer(const char* name)
      : name_(name)
    {
    }
    deadline_timer(const deadline_timer&) = delete;
    deadline_timer& operator=(const deadline_timer&) = delete;
    // deadline_timer(deadline_timer&&) = default;
    // deadline_timer& operator=(deadline_timer&&) = default;
    virtual ~deadline_timer() = 0;

    /**
     * Set timer expiry time relative to now. Cancels all ongoign
     * async_wait() operations.
     *
     * Note that it is possible that even if the expires_from_now()
     * returns zero, expired waits are queued waiting for
     * handlers to be executed.
     *
     * @return Number  of async_wait() operations canceled.
     */
    template <class Duration> size_t expires_from_now(Duration duration)
    {
      return do_expires_from_now(
        std::chrono::duration_cast<std::chrono::microseconds>(duration));
    }

    /**
     * Start asynchronous wait on timer. When the timer expires,
     * handler will be called.
     */
    virtual void async_wait(std::function<void()> handler) = 0;

    /**
     * Cancel all asynchronous operations that are waiting on timer.
     * Note that if the timer has already been expired and is
     * queued for handler execution, the handler passed in async_wait()
     * may still be called after cancel() call.
     *
     * @return Number of wait operations canceled.
     */
    virtual size_t cancel() = 0;

    /**
     * Return timer point of timer expiration.
     */
    virtual Clock::time_point expires_at() const = 0;

    const char* name() const { return name_; }

  protected:
    const char* const name_;

  private:
    virtual size_t do_expires_from_now(std::chrono::microseconds) = 0;
  };

  /**
   * Make a deadline timer with given name.
   *
   * @param name Name of the timer. The name pointer must remain
   *             valid over the whole lifetime of the timer object.
   *
   * @return Shared pointer to deadline timer.
   */
  virtual std::shared_ptr<deadline_timer> make_deadline_timer(const char* name)
    = 0;

  /** Return clock source associated with IoService. */
  virtual const craft::ClockSource& clock_source() const = 0;

  virtual std::string statistics() const = 0;

  virtual size_t run_one() = 0;
  virtual size_t run() = 0;
  virtual void stop() = 0;

  /**
   * Return true if io service is in stopped state.
   */
  virtual bool stopped() const { return false; }

  /** Interface for status observers */
  class StatusObserver {
  public:
    virtual ~StatusObserver() = default;
    using ConnectionId = const void*;
    struct Connection {
      ConnectionId id;             /** Unique identifier for the connection. */
      std::string local_endpoint;  /* Local endpoint description. */
      std::string remote_endpoint; /* Remove endpoint description. */
      const char* scheme;          /* Connection scheme. */
    };
    /** Notify about newly established connection.
     *
     * @param connection Connection struct describing the connection.
     */
    virtual void notify_connected(const Connection& connection CRAFT_UNUSED)
    {
    }
    /** Notify disconnected connection.
     *
     * @param id Connection identifier.
     */
    virtual void notify_disconnected(ConnectionId id CRAFT_UNUSED) { }

    /** Notify change in send buffer size.
     *
     * @param id Connection identifier.
     * @param size Current send buffer size.
     */
    virtual void notify_send_buffer_size(
      ConnectionId id CRAFT_UNUSED, size_t size CRAFT_UNUSED)
    {
    }

    /** Notify about sent RPC message.
     *
     * @param msg RPC message that was sent.
     * @param target Target node identifier.
     * @param bytes_transferred Bytes transferred over network
     */
    virtual void notify_rpc_send(
      const std::shared_ptr<const Rpc>& msg CRAFT_UNUSED,
      const Id& target CRAFT_UNUSED,
      size_t bytes_transferred CRAFT_UNUSED)
    {
    }

    /** Notify timer start. Called when timer is set or the expiration
     * time changes.
     *
     * @param name Timer name.
     * @param expires_at Expiration time point.
     */
    virtual void notify_timer_start(const char* name CRAFT_UNUSED,
      craft::Clock::time_point expires_at CRAFT_UNUSED)
    {
    }
    /**
     * Notify timer stop. Called when timer expires or is cancelled.
     */
    virtual void notify_timer_stop(const char* name CRAFT_UNUSED) { }
  };

  /** Register status observer.
   *
   * @throw AlreadyExistsError if already registered.
   */
  virtual void register_status_observer(StatusObserver* observer CRAFT_UNUSED) { }
  /** Deregister status observer.
   *
   * @throw DoesNotExistError if not registered.
   */
  virtual void deregister_status_observer(StatusObserver* observer CRAFT_UNUSED) { }

  /**
   *
   */
  virtual void notify_status_observers(const std::function<void(StatusObserver*)>&) { }

  /**
   * Return the cluster name configured for this IO service, if any.
   */
  virtual std::optional<std::string> get_cluster_name() const
  {
    return std::nullopt;
  }

  /**
   * Install (or, with a null argument, uninstall) a connection
   * policy. Ownership transfers to the IoService. The default
   * implementation is a no-op so IoServices that do not support
   * pluggable policies (e.g. simulated services used in tests)
   * simply ignore it.
   *
   * See io_service_connection_policy.hpp for the semantics.
   */
  virtual void set_connection_policy(
    std::unique_ptr<IoServiceConnectionPolicy> /*policy*/)
  {
  }
};

} // namespace craft

#endif // CRAFT_IO_SERVICE_HPP
