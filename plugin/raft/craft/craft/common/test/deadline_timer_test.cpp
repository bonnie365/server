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

/** @file deadline_timer_test.cpp
 *
 * Test all deadline timer implementations that they have similar
 * behavior.
 */

#include "craft/cluster_io_service.hpp"
#include "craft/mock_io_service.hpp"

#include "craft/deadline_timer_state.hpp"
#include "craft/tcp_stream.hpp"

#include <boost/mpl/vector.hpp>
#include <boost/test/unit_test.hpp>

struct cluster_deadline_timer_fixture {
  craft::TcpStreamFactory stream_factory{};
  craft::RpcReader reader;
  craft::ClusterIoServiceParams io_params{0.};
  craft::ClusterIoService io_service;
  std::shared_ptr<craft::ClusterIoService::deadline_timer> timer;
  cluster_deadline_timer_fixture()
    : io_service {stream_factory, reader, io_params}
    , timer { io_service.make_deadline_timer("cluster") }
  {
  }
};
struct mock_deadline_timer_fixture {
  craft::MockIoService io_service;
  std::shared_ptr<craft::MockIoService::deadline_timer> timer;
  mock_deadline_timer_fixture()
    : io_service {}
    , timer { io_service.make_deadline_timer("mock") }
  {
  }
};

using deadline_timer_fixtures
  = boost::mpl::vector<cluster_deadline_timer_fixture,
     mock_deadline_timer_fixture>;

BOOST_FIXTURE_TEST_CASE_TEMPLATE(
  test_deadline_timer, T, deadline_timer_fixtures, T)
{
  BOOST_REQUIRE(T::timer);
}

BOOST_FIXTURE_TEST_CASE_TEMPLATE(
  test_deadline_expires_from_now, T, deadline_timer_fixtures, T)
{
  BOOST_REQUIRE(T::timer->expires_from_now(std::chrono::milliseconds(5)) == 0);
}

BOOST_FIXTURE_TEST_CASE_TEMPLATE(
  test_deadline_expires_from_now_cancels, T, deadline_timer_fixtures, T)
{
  T::timer->expires_from_now(std::chrono::hours(1));
  bool called { false };
  T::timer->async_wait([&called]() { called = true; });
  BOOST_REQUIRE(T::timer->expires_from_now(std::chrono::hours(1)) == 1);
  T::io_service.run_one();
  BOOST_REQUIRE(! called);
}

BOOST_FIXTURE_TEST_CASE_TEMPLATE(
  test_deadline_async_wait, T, deadline_timer_fixtures, T)
{
  T::timer->expires_from_now(std::chrono::milliseconds(5));
  bool called { false };
  T::timer->async_wait([&called]() { called = true; });
  T::io_service.run_one();
  BOOST_REQUIRE(called);
}

BOOST_FIXTURE_TEST_CASE_TEMPLATE(
  test_deadline_async_wait_2, T, deadline_timer_fixtures, T)
{
  T::timer->expires_from_now(std::chrono::milliseconds(5));
  size_t called {};
  T::timer->async_wait([&called]() { ++called; });
  T::timer->async_wait([&called]() { ++called; });
  T::io_service.run_one();
  T::io_service.run_one();
  BOOST_REQUIRE(called == 2);
}

BOOST_FIXTURE_TEST_CASE_TEMPLATE(
  test_deadline_timer_cancel_before_expire, T, deadline_timer_fixtures, T)
{
  T::timer->expires_from_now(std::chrono::hours(1));
  bool called { false };
  T::timer->async_wait([&called]() { called = true; });
  BOOST_REQUIRE(T::timer->cancel() == 1);
  T::io_service.run_one();
  BOOST_REQUIRE(! called);
}

BOOST_FIXTURE_TEST_CASE_TEMPLATE(
  test_deadline_timer_cancel_before_expire_2, T, deadline_timer_fixtures, T)
{
  T::timer->expires_from_now(std::chrono::hours(1));
  size_t called {};
  T::timer->async_wait([&called]() { ++called; });
  T::timer->async_wait([&called]() { ++called; });
  BOOST_REQUIRE(T::timer->cancel() == 2);
  T::io_service.run_one();
  T::io_service.run_one();
  BOOST_REQUIRE(! called);
}

struct deadline_timer_state_fixture {
  craft::MockIoService io_service;
  std::shared_ptr<craft::MockIoService::mock_deadline_timer> timer;
  std::shared_ptr<craft::DeadlineTimerState> state;
  deadline_timer_state_fixture()
    : io_service {}
    , timer { io_service.make_mock_deadline_timer() }
    , state { std::make_shared<craft::DeadlineTimerState>(io_service, timer) }
  {
  }
  ~deadline_timer_state_fixture() { state->cleanup(); }
  craft::Clock::time_point cur_time() {
    return io_service.clock_source().cur_time();
  }
  void inc_time(const craft::Clock::duration& duration)
  {
    io_service.clock.inc_time(duration);
  }
};

BOOST_FIXTURE_TEST_CASE(test_deadline_timer_state, deadline_timer_state_fixture)
{
  BOOST_REQUIRE(! state->is_active());
}

BOOST_FIXTURE_TEST_CASE(
  test_deadline_timer_state_expires_from_now, deadline_timer_state_fixture)
{
  bool called {};
  state->expires_from_now(
    std::chrono::seconds(1), [&called]() { called = true; });
  BOOST_REQUIRE(state->is_active());
  BOOST_REQUIRE(
    state->expires_at() == cur_time() + std::chrono::seconds(1));
  inc_time(std::chrono::seconds(1));
  io_service.run_one();
  BOOST_REQUIRE(called);
  BOOST_REQUIRE(timer->handlers.size() == 0);
  BOOST_REQUIRE(! state->is_active());
}

BOOST_FIXTURE_TEST_CASE(test_deadline_timer_state_expires_from_from_handler,
  deadline_timer_state_fixture)
{
  bool called {};
  state->expires_from_now(std::chrono::seconds(1), [&called, this]() {
    called = true;
    state->expires_from_now(
      std::chrono::seconds(1), [&called]() { called = true; });
  });
  BOOST_REQUIRE(state->is_active());
  BOOST_REQUIRE(
    state->expires_at() == cur_time() + std::chrono::seconds(1));
  inc_time(std::chrono::seconds(1));
  io_service.run_one();
  BOOST_REQUIRE(called);
  BOOST_REQUIRE(state->is_active());
  called = false;
  inc_time(std::chrono::seconds(1));
  io_service.run_one();
  BOOST_REQUIRE(called);
  BOOST_REQUIRE(! state->is_active());
}

BOOST_FIXTURE_TEST_CASE(
  test_deadline_timer_state_reset_forward, deadline_timer_state_fixture)
{
  bool called {};
  state->expires_from_now(
    std::chrono::seconds(1), [&called]() { called = true; });
  BOOST_REQUIRE(state->is_active());
  BOOST_REQUIRE(
    state->expires_at() == cur_time() + std::chrono::seconds(1));
  inc_time(std::chrono::seconds(1));
  state->reset(std::chrono::seconds(1));
  // Underlying deadline timer expired and caused the timer
  // to be reset, but the handler passed from expires_from_now()
  // must have not been called.
  BOOST_REQUIRE(io_service.run_one() == 1);
  BOOST_REQUIRE(state->is_active());
  BOOST_REQUIRE(! called);
  BOOST_REQUIRE(
    state->expires_at() == cur_time() + std::chrono::seconds(1));
  BOOST_REQUIRE(timer->handlers.size() == 1);
  BOOST_REQUIRE(io_service.deadline_timer_);
  inc_time(std::chrono::seconds(1));
  io_service.run_one();
  BOOST_REQUIRE(called);
  BOOST_REQUIRE(! state->is_active());
  BOOST_REQUIRE(! io_service.deadline_timer_);
}

BOOST_FIXTURE_TEST_CASE(
  test_deadline_timer_state_reset_backward, deadline_timer_state_fixture)
{
  bool called {};
  state->expires_from_now(
    std::chrono::seconds(3), [&called]() { called = true; });
  BOOST_REQUIRE(state->is_active());
  BOOST_REQUIRE(
    state->expires_at() == cur_time() + std::chrono::seconds(3));
  inc_time(std::chrono::seconds(1));
  io_service.run_one();
  BOOST_REQUIRE(state->is_active());
  BOOST_REQUIRE(
    state->expires_at() == cur_time() + std::chrono::seconds(2));

  state->reset(std::chrono::seconds(1));
  BOOST_REQUIRE(state->is_active());
  BOOST_REQUIRE(
    state->expires_at() == cur_time() + std::chrono::seconds(1));
  BOOST_REQUIRE(timer->handlers.size() == 1);
  inc_time(std::chrono::seconds(1));
  io_service.run_one();
  BOOST_REQUIRE(called);
}

BOOST_FIXTURE_TEST_CASE(
  test_deadline_timer_state_reset_from_handler, deadline_timer_state_fixture)
{
  bool called {};
  state->expires_from_now(std::chrono::seconds(1), [&called, this]() {
    called = true;
    state->reset(std::chrono::seconds(1));
  });
  BOOST_REQUIRE(state->is_active());
  BOOST_REQUIRE(
    state->expires_at() == cur_time() + std::chrono::seconds(1));
  inc_time(std::chrono::seconds(1));
  io_service.run_one();
  BOOST_REQUIRE(called);
  BOOST_REQUIRE(state->is_active());
}

BOOST_FIXTURE_TEST_CASE(
  test_deadline_timer_cancel, deadline_timer_state_fixture)
{
  bool called {};
  state->expires_from_now(
    std::chrono::seconds(1), [&called]() { called = true; });
  state->cancel();
  BOOST_REQUIRE(! io_service.deadline_timer_);
  io_service.run_one();
  BOOST_REQUIRE(! called);
}

// Timer is canceled while it is queued in io_service completion queue
BOOST_FIXTURE_TEST_CASE(
  test_deadline_timer_cancel_queued, deadline_timer_state_fixture)
{
  bool called {};
  state->expires_from_now(
    std::chrono::seconds(1), [&called]() { called = true; });

  // MAke copy of handler function which was passed to timer. This will
  // be called after cancel to simulate underlying timer expire after cancel.
  auto handler { timer->handlers.front() };
  state->cancel();
  handler();
  BOOST_REQUIRE(! called);
}

BOOST_FIXTURE_TEST_CASE(test_deadline_timer_expires_from_now_after_cancel,
  deadline_timer_state_fixture)
{
  bool called {};
  state->expires_from_now(
    std::chrono::seconds(1), [&called]() { called = true; });
  state->cancel();
  state->expires_from_now(
    std::chrono::seconds(2), [&called]() { called = true; });
}

// A wait which the io_service has already completed cannot be canceled.
// Its completion must not call the handler after the timer state has
// been canceled and armed again.
BOOST_FIXTURE_TEST_CASE(test_deadline_timer_state_stale_completion,
  deadline_timer_state_fixture)
{
  size_t called {};
  state->expires_from_now(std::chrono::seconds(1), [&called]() { ++called; });

  /* Copy of the completion the io_service holds. The timer expires and
   * the io_service queues the completion, but does not call it yet. */
  auto stale { timer->handlers.front() };
  inc_time(std::chrono::seconds(1));

  // Cancel and arm again, the way a handler does when it re-evaluates.
  state->cancel();
  state->expires_from_now(std::chrono::seconds(1), [&called]() { ++called; });

  // The new expiration time passes before the stale completion runs.
  inc_time(std::chrono::seconds(2));
  stale();
  BOOST_REQUIRE(called == 0);
  BOOST_REQUIRE(state->is_active());

  // The wait from the second arming is not affected.
  io_service.run_one();
  BOOST_REQUIRE(called == 1);
  BOOST_REQUIRE(! state->is_active());
}

// Same as above with a handler which arms the timer again. A stale
// completion used to call the handler here, and the handler then armed
// the timer while the wait from the previous arming was still in
// progress.
BOOST_FIXTURE_TEST_CASE(test_deadline_timer_state_stale_completion_rearms,
  deadline_timer_state_fixture)
{
  size_t called {};
  std::function<void()> arm;
  arm = [&]() {
    ++called;
    state->expires_from_now(std::chrono::seconds(1), arm);
  };
  state->expires_from_now(std::chrono::seconds(1), arm);

  auto stale { timer->handlers.front() };
  inc_time(std::chrono::seconds(1));

  state->cancel();
  state->expires_from_now(std::chrono::seconds(1), arm);

  inc_time(std::chrono::seconds(2));
  stale();
  BOOST_REQUIRE(called == 0);
  BOOST_REQUIRE(state->is_active());

  io_service.run_one();
  BOOST_REQUIRE(called == 1);
  BOOST_REQUIRE(state->is_active());
}
