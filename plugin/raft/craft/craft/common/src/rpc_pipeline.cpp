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

#include "craft/rpc_pipeline.hpp"

#include "runtime_assert.hpp"

craft::RpcPipeline::RpcPipeline()
  : next_seqno_()
  , next_result_()
  , waiting_send_()
  , waiting_result_()
  , waiting_result_size_()
  , max_depth_(default_max_depth)
  , restarting_()
{
}

void craft::RpcPipeline::call(const std::shared_ptr<const Rpc>& call, size_t payload_size,
  const call_handler_type& send_func)
{
  runtime_assert(call->rpc_id().seqno() == next_seqno_);
  auto ret = waiting_send_.insert(
    std::make_pair(call->rpc_id().seqno(), value_type { call, payload_size }));
  runtime_assert(ret.second);
  ++next_seqno_;
  LOG_DEBUG_F("rpc_pipeline") << "Call " << *call;
  if (! restarting_) {
    do_process_calls(send_func);
  }
}

void craft::RpcPipeline::result(const std::shared_ptr<const Rpc>& result,
    const call_handler_type& send_func, const result_handler_type& recv_func)
{
  LOG_DEBUG_F("rpc_pipeline") << "Result: " << *result;
  auto i(waiting_result_.find(result->rpc_id().seqno()));
  if (i != waiting_result_.end() && ! i->second.result) {
    i->second.result = result;
    do_deliver_results(recv_func);
    do_process_calls(send_func);
  }
}

void craft::RpcPipeline::cancel(const cancel_handler_type& cancel_func)
{
  for (const auto& val :  waiting_result_) {
    cancel_func(val.second.call);
  }
  waiting_result_.clear();
  for (const auto& val : waiting_send_) {
    cancel_func(val.second.call);
  }
  waiting_send_.clear();
}

void craft::RpcPipeline::reset()
{
  next_seqno_ = RpcSeqno();
  next_result_ = RpcSeqno();
  waiting_send_.clear();
  waiting_result_.clear();
  waiting_result_size_ = 0;
  restarting_ = false;
  // Note: max_depth_ is intentionally left untouched. It is configured
  // once by the owner of the pipeline and must survive a reset.
}

void craft::RpcPipeline::max_depth(size_t max_size)
{
  runtime_assert(max_size > 0);
  max_depth_ = max_size;
}

void craft::RpcPipeline::restarting()
{
  restarting_ = true;
}

void craft::RpcPipeline::restart(const call_handler_type& send_func)
{
  std::for_each(waiting_result_.begin(), waiting_result_.end(),
    [this](const auto& call) { waiting_send_.insert(call); });
  waiting_result_.clear();

  if (! waiting_send_.empty()) {
    auto first = waiting_send_.begin();
    auto rpc = first->second.call;
    waiting_result_.insert(*first);
    waiting_send_.erase(first);
    waiting_result_size_ = waiting_result_.begin()->second.payload_size;
    restarting();
    send_func(rpc, true);
  }
}

size_t craft::RpcPipeline::compute_size(rpc_map& map)
{
  size_t ret { 0 };
  for (auto i = map.begin(); i != map.end(); ++i) {
    ret += i->second.payload_size;
  }
  return ret;
}

// Send calls until the max pipeline length is reached.
void craft::RpcPipeline::do_process_calls(const call_handler_type& send_func)
{
  // TODO: This is O(n)
  waiting_result_size_ = compute_size(waiting_result_);

  if (waiting_result_size_ >= max_depth_) {
    LOG_DEBUG_F("rpc_pipeline") << "do_process_calls waiting_result_size: "
      << waiting_result_size_ << " exceeds max_depth: " << max_depth_;
    return;
  }

  for (auto request = waiting_send_.begin(); request != waiting_send_.end();
       request = waiting_send_.begin()) {
    auto rpc = request->second.call;
    waiting_result_size_ += request->second.payload_size;
    waiting_result_.insert(*request);
    waiting_send_.erase(request);
    send_func(rpc, false);
    if (waiting_result_size_ >= max_depth_)
      break;
  }
}

// Deliver results for continuous part of received results.
void craft::RpcPipeline::do_deliver_results(const result_handler_type& func)
{
  for (auto request = waiting_result_.begin();
       request != waiting_result_.end() && request->second.result;
       request = waiting_result_.begin()) {
    runtime_assert(next_result_ == request->second.result->rpc_id().seqno());
    restarting_ = false;
    ++next_result_;
    auto result { std::move(request->second.result) };
    auto payload_size { request->second.payload_size };
    waiting_result_.erase(request);
    func(result);
    waiting_result_size_ -= payload_size;
  }
}
