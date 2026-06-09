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

#include "craft/deadline_timer_state.hpp"

#include <cassert>

craft::DeadlineTimerState::DeadlineTimerState(
  IoService& io_service, const std::string& name)
  : io_service_(io_service)
  , name_(name)
  , timer_(io_service.make_deadline_timer(name_.c_str()))
  , expires_at_(craft::Clock::time_point::max())
  , handler_func_()
{
}

craft::DeadlineTimerState::DeadlineTimerState(IoService& io_service,
  const std::shared_ptr<craft::IoService::deadline_timer>& timer)
  : io_service_(io_service)
  , name_(timer->name())
  , timer_(timer)
  , expires_at_(craft::Clock::time_point::max())
  , handler_func_()
{
}

craft::DeadlineTimerState::~DeadlineTimerState()
{
  if (is_active())
    cancel();
}

void craft::DeadlineTimerState::do_expires_from_now(
  std::chrono::microseconds duration, std::function<void()> handler)
{
  NLOG_DEBUG_F(timer_->name(), "dlt_state") << "expires_from_now";
  assert(expires_at_ == craft::Clock::time_point::max());
  handler_func_ = [self = shared_from_this(), handler = std::move(handler)]() {
    NLOG_DEBUG_F(self->timer_->name(), "dlt_state") << "handle";
    // Was canceled before this handler was called
    if (self->expires_at_ == craft::Clock::time_point::max()) {
      NLOG_DEBUG_F(self->timer_->name(), "dlt_state") << "handle canceled";
      assert(! self->handler_func_);
      return;
    }
    auto remaining {
      self->remaining_until_expiration<std::chrono::microseconds>()
    };
    // Was reset with later expiration time
    if (remaining > std::chrono::microseconds(0)) {
      NLOG_DEBUG_F(self->timer_->name(), "dlt_state")
        << "handle remaining " << remaining.count();
      self->timer_->expires_from_now(remaining);
      self->do_notify_start();
      self->timer_->async_wait(self->handler_func_);
      return;
    }
    NLOG_DEBUG_F(self->timer_->name(), "dlt_state") << "handle call handler";
    self->expires_at_ = craft::Clock::time_point::max();
    self->do_notify_stop();
    handler();
  };
  expires_at_ = io_service_.clock_source().cur_time() + duration;
  auto check { timer_->expires_from_now(duration) };
  assert(check == 0);
  (void)check;
  do_notify_start();
  timer_->async_wait(handler_func_);
}

void craft::DeadlineTimerState::do_reset(std::chrono::microseconds duration)
{
  NLOG_DEBUG_F(timer_->name(), "dlt_state") << "reset";
  assert(handler_func_);
  // Moving forward, timer will be reset when it expires
  auto remaining { remaining_until_expiration<std::chrono::microseconds>() };
  if (is_active() && remaining > std::chrono::microseconds(0)) {
    NLOG_DEBUG_F(timer_->name(), "dlt_state")
      << "timer active, remaining " << remaining.count();
    expires_at_ = io_service_.clock_source().cur_time() + duration;
    do_notify_start();
    return;
  }

  if (is_active()) {
    timer_->cancel();
  }
  timer_->expires_from_now(duration);
  expires_at_ = io_service_.clock_source().cur_time() + duration;
  do_notify_start();
  timer_->async_wait(handler_func_);
}

void craft::DeadlineTimerState::cancel()
{
  NLOG_DEBUG_F(timer_->name(), "dlt_state") << "cancel";
  assert(handler_func_);
  timer_->cancel();
  handler_func_ = nullptr;
  expires_at_ = craft::Clock::time_point::max();
  do_notify_stop();
}

std::string craft::DeadlineTimerState::status() const
{
  std::string ret;
  if (expires_at_ != craft::Clock::time_point::max()) {
    ret += "on:";
    auto remaining { remaining_until_expiration<std::chrono::microseconds>() };
    ret += std::to_string(remaining.count());
  } else {
    ret += "off:0";
  }
  return ret;
}

void craft::DeadlineTimerState::do_notify_start() const
{
  io_service_.notify_status_observers(
    [this](auto obs) { obs->notify_timer_start(timer_->name(), expires_at_); });
}

void craft::DeadlineTimerState::do_notify_stop() const
{
  io_service_.notify_status_observers(
    [this](auto obs) { obs->notify_timer_stop(timer_->name()); });
}
