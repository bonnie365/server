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

#include "craft/mock_io_service.hpp"

#include "runtime_assert.hpp"

#include <algorithm> // std::find_if

//
// Deadline timer
//

craft::FakeClockSource craft::MockIoService::clock{};

void craft::MockIoService::mock_deadline_timer::async_wait(
  std::function<void()> hand)
{
  io_service.deadline_timer_ = this;
  handlers.push_back(hand);
}

size_t craft::MockIoService::mock_deadline_timer::cancel()
{
  auto ret { handlers.size() };
  std::for_each(handlers.begin(), handlers.end(), [](auto& h) { h = nullptr; });
  handlers.clear();
  io_service.deadline_timer_ = nullptr;
  return ret;
}

size_t craft::MockIoService::mock_deadline_timer::do_expires_from_now(
  std::chrono::microseconds duration)
{
  expires_at_ = io_service.clock_source().cur_time() + duration;
  return cancel();
}

//
// IO Service interface
//

craft::IoService::cluster_connect_result craft::MockIoService::cluster_connect(
  const Id& id, const Address& address)
{
  connect_queue_.push_back(address);
  if (expect_connect)
    expect_connect(id, address);
  return cluster_connect_result::success;
}

void craft::MockIoService::close(const Id&) { }

void craft::MockIoService::send(const std::shared_ptr<const Rpc>& rpc, const Id& dest)
{
  if (no_buffer_space_error_) {
    throw NoBufferSpaceError();
  }
  log_info() << " send " << *rpc << " to " << dest;
  rpc_queue_.push_back(std::make_pair(dest, rpc));
}

craft::Address craft::MockIoService::pop_connect()
{
  if (connect_queue_.empty()) {
    return Address {};
  }
  auto ret = connect_queue_.front();
  connect_queue_.pop_front();
  return ret;
}

std::pair<craft::Id, std::shared_ptr<const craft::Rpc>>
craft::MockIoService::pop_rpc()
{
  log_info() << "pop_rpc(): " << rpc_queue_.size() << " messages";
  auto ret(std::make_pair(Id(), std::shared_ptr<const Rpc>()));
  if (rpc_queue_.empty() == false) {
    ret = rpc_queue_.front();
    rpc_queue_.pop_front();
  }
  return ret;
}

size_t craft::MockIoService::run_one()
{
  if (deadline_timer_) {
    log_info() << "deadline_timer: " << deadline_timer_->name() << " handlers "
               << deadline_timer_->handlers.size();
    auto handler { deadline_timer_->handlers.front() };
    deadline_timer_->handlers.pop_front();
    if (deadline_timer_->handlers.empty()) {
      deadline_timer_ = nullptr;
    }
    handler();
    return 1;
  }
  return 0;
}
