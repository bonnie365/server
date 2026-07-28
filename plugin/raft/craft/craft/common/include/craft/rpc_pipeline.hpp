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

/** @file pipeline.hpp
 *
 * RPC pipeline.
 *
 * Pipeline provides FIFO ordering for RPCs. Results are delivered in
 * the same order they were sent regardless of the order in which
 * result messages are received.
 *
 * In order to increase throughput, pipeline may batch several RPC
 * calls together and send them as one if the maximum pipeline depth
 * in bytes is not exceeded.
 */

#ifndef CRAFT_RPC_PIPELINE_HPP
#define CRAFT_RPC_PIPELINE_HPP

#include "craft/rpc.hpp"

#include "seqmap.hpp"

#include <boost/container/small_vector.hpp>

#include <iostream>

namespace craft {
/**
 * Rpc must be copyable and default constructible.
 */
class RpcPipeline {
public:
  template <typename K, typename V> using flat_map = Seqmap<K, V>;
  using key_type = RpcSeqno;
  struct value_type {
    std::shared_ptr<const Rpc> call {};
    size_t payload_size {};
    std::shared_ptr<const Rpc> result {};
  };
  using rpc_map = flat_map<key_type, value_type>;

  /** Default maximum pipeline depth in bytes. Owners of a pipeline are
   * expected to configure the depth explicitly with max_depth(). This
   * default is deliberately high so that a missed configuration does not
   * silently serialize the pipeline to one request in flight. */
  static constexpr size_t default_max_depth { 10000000 };

  using call_handler_type
    = std::function<void(const std::shared_ptr<const Rpc>&, bool is_retrans)>;
  using result_handler_type
    = std::function<void(const std::shared_ptr<const Rpc>&)>;
  using cancel_handler_type
    = std::function<void(const std::shared_ptr<const Rpc>&)>;

  /**
   * Default constructor.
   */
  RpcPipeline();

  /**
   * Return RPC seqno for the next call.
   */
  RpcSeqno next_seqno() const { return next_seqno_; }

  RpcSeqno head_seqno() const
  {
    return (waiting_result_.empty()
        ? (waiting_send_.empty() ? next_seqno_ : waiting_send_.cbegin()->first)
        : waiting_result_.cbegin()->first);
  }
  /**
   * Send RPC call message.
   *
   * Payload size argument is used for pipeline depth.
   *
   * @param call Call message.
   * @param payload_size Size of message payload.
   * @param send_func Function to handle the send operation.
   */
  void call(const std::shared_ptr<const Rpc>& call, size_t payload_size,
    const call_handler_type& send_func);

  /**
   * Handle RPC result message and deliver results in
   * continuous range. Sends calls in waiting queue.
   *
   * @param result RPC result message.
   * @param send_func Function to handle send operation.
   * @param recv_func Function to handle result.
   */
  void result(const std::shared_ptr<const Rpc>& result, const call_handler_type& send_func,
    const result_handler_type& recv_func);

  /**
   * Cancel all pending requests, call cancel_func for all queued
   * call messages.
   *
   * @param cancel_func Function to handle cancellation.
   */
  void cancel(const cancel_handler_type& cancel_func);

  /**
   * Clear pipeline state so that the next call starts over from RPC
   * seqno zero. Queued calls are discarded without notifying the
   * caller, use cancel() before reset() if the pending calls must be
   * completed with an error.
   *
   * The configured maximum depth is preserved.
   */
  void reset();

  /**
   * Set maximum batch size.
   *
   * @param max_size Maximum size of message batch.
   */
  void max_depth(size_t max_size);

  /**
   * Signal pipeline that it will restart soon.
   */
  void restarting();
  /**
   * Restart pipeline. This call will retransmit all calls
   * without result. If no such a calls were found,
   * sending resumes for waiting to send queue.
   *
   * @param send_func Function to handle send operation.
   */
  void restart(const call_handler_type& send_func);

  /** Return number of calls in pipeline. */
  size_t size() const
  {
    return (waiting_send_.size() + waiting_result_.size());
  }

  /** Return current pipeline depth */
  size_t depth() const { return waiting_result_size_; }

  /** Return number of calls waiting to be sent */
  size_t waiting_send() const { return waiting_send_.size(); }
  /**
   * Return number of calls which have been send and are
   * waiting for result.
   */
  size_t waiting_result() const { return waiting_result_.size(); }

private:
  // Helper to compute number of bytes for messages in rpc_map.
  size_t compute_size(rpc_map& map);
  // Send calls until the max pipeline length is reached.
  void do_process_calls(const call_handler_type& send_func);
  // Deliver results for continuous part of received results.
  void do_deliver_results(const result_handler_type& func);

  /** Seqno for next RPC operation. */
  RpcSeqno next_seqno_;
  /** Next result seqno to be delivered */
  RpcSeqno next_result_;
  /** Calls waiting for sending */
  rpc_map waiting_send_;
  /** Calls waiting for result */
  rpc_map waiting_result_;
  /** Total number of bytes transmitted for requests waiting for
   * response a.k.a. pipeline depth */
  size_t waiting_result_size_;
  /** Maximum depth of pipeline. */
  size_t max_depth_;
  /** Set to true when pipeline is restarted. Set back to false
   * after first valid result is delivered. */
  bool restarting_;
};
} // namespace craft

#endif // CRAFT_PIPELINE_HPP
