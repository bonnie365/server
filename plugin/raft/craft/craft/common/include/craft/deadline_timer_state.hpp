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

/** @file deadline_timer_state.hpp
 *
 * Deadline timer state implements a wrapper class around
 * io_service::deadline_timer and serves two purposes.
 *
 * 1) Constantly resetting a timer, for example when sending
 *    messages, may become costly operation. The deadline timer state
 *    interface allows resetting the timer without canceling underlying
 *    io_service::deadline_timer, amortizing the computational cost.
 *
 * 2) Deadline timers as implemented in Asio 1.14.1 have a bit nasty
 *    property: The timer hander may be called after the cancel call
 *    if the timer was about to expire or just expired before cancel
 *    call and the handler invocation was waiting in queue. Asio
 *    cannot cancel such a completion and passes it a success status,
 *    so it is indistinguishable from a genuine expiration. This class
 *    deals with it by tagging every wait it starts with a generation
 *    number. A completion whose generation is no longer the current
 *    one is discarded.
 */

#ifndef CRAFT_DEADLINE_TIMER_STATE_HPP
#define CRAFT_DEADLINE_TIMER_STATE_HPP

#include "craft/io_service.hpp"

#include <cstdint>
#include <memory>

namespace craft {
class DeadlineTimerState
  : public std::enable_shared_from_this<DeadlineTimerState> {
public:
  /**
   * Construct deadline timer state. This constuctor takes
   * the io_service and timer name as arguments and uses
   * io_service.make_deadline_timer() to create the timer
   * object internally.
   *
   * @param io_service Reference to io_service.
   * @param name Name of the timer.
   */
  DeadlineTimerState(IoService& io_service, const std::string& name);
  /**
   * Construct deadline timer state. This constructor takes the
   * io_service and timer created by the caller as arguments.
   *
   * @param io_service Reference to io_service.
   * @param timer Shared pointer to timer.
   */
  DeadlineTimerState(IoService& io_service,
    const std::shared_ptr<IoService::deadline_timer>& timer);

  /** Destructor. */
  ~DeadlineTimerState();
  /**
   * Sets expiration from now with handler. Assumes that
   * state is not active.
   */
  template <class Duration>
  void expires_from_now(Duration duration, std::function<void()> handler)
  {
    do_expires_from_now(
      std::chrono::duration_cast<std::chrono::microseconds>(duration), handler);
  }

  /**
   * Change expiration time without changing handler.
   * Assumes that state is active.
   */
  template <class Duration> void reset(Duration duration)
  {
    do_reset(std::chrono::duration_cast<std::chrono::microseconds>(duration));
  }

  /**
   * Cancel the timer. Assumes that the state is active.
   * Guarantees that the handler passed in expires_from_now()
   * is not called after this call.
   */
  void cancel();

  /**
   * Cleanup the timer state. Cancels the timer if active.
   *
   * Because DeadlineTimerStates are required to be shared
   * pointers, they may remain lingering in the background
   * task queue even after the state object has gone out of scope
   * in parent context. Cleanup is a shorthand to check if
   * the timer is active and cancel it so that the handler
   * does not get called if the underlying timer expires
   * afterwards.
   *
   * Cleanup also clears internal state to break
   * up the possible cycle between shrad pointers of
   * DeadlineTimerState, timer and internal handler function object.
   */
  void cleanup()
  {
    if (is_active())
      cancel();
    // Discard a completion which is already waiting in the queue.
    ++generation_;
    handler_func_ = nullptr;
  }

  /**
   * Return true if the timer is active.
   */
  bool is_active() const { return (expires_at_ != Clock::time_point::max()); }

  /**
   * Return time point of the timer expiration.
   */
  Clock::time_point expires_at() const { return expires_at_; }

  /**
   * Return remaining time in microseconds.
   */
  template <class Duration> Duration remaining_until_expiration() const
  {
    return (std::chrono::duration_cast<Duration>(
      expires_at_ - io_service_.clock_source().cur_time()));
  }

  /**
   * Return timer status. The timeout in status is expressed in
   * microseconds. If the timer is not active, the timeout value is
   * zero.
   */
  std::string status() const;

private:
  void do_expires_from_now(std::chrono::microseconds, std::function<void()>);
  void do_reset(std::chrono::microseconds);
  /** Start a wait on the underlying timer for the next generation. */
  void do_async_wait();
  /** Completion of a wait started by do_async_wait(). */
  void handle_expiry(std::uint64_t generation);
  void do_notify_start() const;
  void do_notify_stop() const;

  IoService& io_service_;
  std::string name_;
  std::shared_ptr<IoService::deadline_timer> timer_;
  Clock::time_point expires_at_;
  std::function<void()> handler_func_;
  /** Generation of the wait which is currently in progress. */
  std::uint64_t generation_;
};

} // namespace craft

#endif // CRAFT_DEADLINE_TIMER_STATE_hPP
