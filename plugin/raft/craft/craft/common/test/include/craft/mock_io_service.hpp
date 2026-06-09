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

//
// Mock IO service for unit tests.
//

#pragma once
#ifndef CRAFT_MOCK_IO_SERVICE
#define CRAFT_MOCK_IO_SERVICE

#include "craft/io_service.hpp"

#include "fake_clock_source.hpp"

#include <cassert>

#include <deque>
#include <map>

namespace craft {
class MockIoService : public IoService {
public:
  MockIoService()
    : IoService()
    , expect_connect()
    , connect_queue_()
    , rpc_queue_()
    , funcs_()
    , no_buffer_space_error_()
  {
    ClockSource::set(&clock);
    Logger::global_clock(&clock);
  }
  ~MockIoService() override {
    ClockSource::set(nullptr);
  }
  MockIoService(const MockIoService&) = delete;
  MockIoService& operator=(const MockIoService&) = delete;

  void register_handler(
    const std::shared_ptr<IoServiceConnectionHandler>&) override
  {
    // throw NotImplementedError();
  }
  void unregister_handler(
    const std::shared_ptr<IoServiceConnectionHandler>&) override
  {
    // throw NotImplementedError();
  }

  void register_handler(
    const Id&, Rpc::type_id, IoServiceHandler::rpc_handler_func) override
  {
  }
  void deregister_handler(const Id&, Rpc::type_id) override { }

  void register_target(const Id&, const std::string&) override { }
  void deregister_target(const Id&, const std::string&) override { }
  void listen(const Address&) override { }
  void close() override { }
  Address listen_address() const override { return { "127.0.0.1", 10001 }; }
  cluster_connect_result cluster_connect(const Id&, const Address&) override;
  void cluster_disconnect() override { }
  void async_connect(
    const Address&, async_connect_completion_handler_type) override
  {
    throw NotImplementedError();
  }
  void async_resolve(
    const std::string&, unsigned short, async_resolve_handler_type) override
  {
    throw NotImplementedError();
  }
  void register_rest(const std::string&, rest_handler_type) override { }
  void deregister_rest(const std::string&) override { }

  std::function<void(const Id&, const Address&)> expect_connect;
  void close(const Id&) override;
  void send(const std::shared_ptr<const Rpc>&, const Id&) override;

  void broadcast(const std::shared_ptr<const Rpc>& rpc,
    const IoService::broadcast_group& target_ids) override
  {
    for (const auto& t : target_ids) {
      send(rpc, t);
    }
  }

  void relayed_broadcast(
    const craft::MessageFrame::Type& /* type */,
    const std::shared_ptr<const Buffer>& /* buf */,
    const IoService::broadcast_group& /* relay_targets*/) override
  {
    // Not implemented
  }

  /* In order to get posted functions executed, exec_func() must be
   * called separately. */
  bool post(std::function<void(const craft::error_code&)> fn) override
  {
    funcs_.push_back(std::move(fn));
    return false;
  }

  // Fake clock source. Made public so that the tests can access it
  // directly.
  static FakeClockSource clock;
  const ClockSource& clock_source() const override {
    return clock;
  }

  // Mocked deadline timer, implements io_service::deadline_timer.
  // Expects that only one timer at the time is used.
  struct mock_deadline_timer : public deadline_timer {
    mock_deadline_timer(MockIoService& ios)
      : deadline_timer("mock")
      , io_service(ios)
      , expires_at_ {}
      , handlers {}
    {
    }
    ~mock_deadline_timer() override { handlers.clear(); }

    void async_wait(std::function<void()> hand) override;
    size_t cancel() override;
    size_t do_expires_from_now(std::chrono::microseconds duration) override;
    Clock::time_point expires_at() const override { return expires_at_; }
    MockIoService& io_service;
    Clock::time_point expires_at_;
    std::deque<std::function<void()>> handlers;
  };
  mock_deadline_timer* deadline_timer_ {};
  std::shared_ptr<mock_deadline_timer> make_mock_deadline_timer()
  {
    return std::make_shared<mock_deadline_timer>(*this);
  }
  std::shared_ptr<deadline_timer> make_deadline_timer(const char*) override
  {
    return std::make_shared<mock_deadline_timer>(*this);
  }

  std::string statistics() const override
  {
    throw NotImplementedError();
  }

  // Run one handles currently only deadline timer
  size_t run_one() override;

  //
  // Methods run() won't be implemented, but more specific
  // methods to expire a timer or trigger a network event delivery
  // will be defined below.
  //
  size_t run() override { throw NotImplementedError(); }
  void stop() override { throw NotImplementedError(); }
  //
  // Methods to manipulate the state
  //

  //
  // Pop a single connect event from the queue.
  //
  // @return A string containing address to the remote connection
  //         endpoint.
  //
  Address pop_connect();

  //
  // Pop a single message from the queue
  //
  std::pair<Id, std::shared_ptr<const Rpc>> pop_rpc();

  /** Execute one function. Throws if not scheduled functions. */
  void exec_func() {
    if (funcs_.empty()) {
      CRAFT_RUNTIME_ERROR("No functions to execute");
    }
    auto fn = std::move(funcs_.front());
    funcs_.pop_front();
    fn(ErrorCode{});
  }

  /** Execute all scheduled functions, if any. */
  void exec_funcs() {
    while (! funcs_.empty()) {
      auto fn = std::move(funcs_.front());
      funcs_.pop_front();
      fn(ErrorCode{});
    }
  }

  // Make next call to send/broadcast throw no buffer space error
  void no_buffer_space_error(bool no_buffer_space_error)
  {
    no_buffer_space_error_ = no_buffer_space_error;
  }

  // Observers
  size_t timers_set() const { return (deadline_timer_ ? 1 : 0); }
  Clock::time_point timers_next_expiration() const
  {
    if (deadline_timer_) {
      return deadline_timer_->expires_at();
    }
    return Clock::time_point();
  }

private:
  std::deque<Address> connect_queue_;
  std::deque<std::pair<Id, std::shared_ptr<const Rpc>>> rpc_queue_;
  std::deque<std::function<void(const ErrorCode)>> funcs_;
  bool no_buffer_space_error_;
};
} // namespace craft

#endif // CRAFT_MOCK_IO_SERVICE
