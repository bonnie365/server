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

#include <boost/test/unit_test.hpp>
#include <functional>

class fake_rpc : public craft::Rpc {
public:
  fake_rpc(craft::RpcSeqno rpc_seqno, size_t value)
    : craft::Rpc(craft::Rpc::fake, craft::Id("fake"),
      craft::RpcId(craft::Id("fake"), rpc_seqno))
    , value_(value)
  {
  }
  size_t value() const { return value_; }
  void accept(craft::RpcVisitor&) const override { }
private:
  void do_write_capnp(craftp::Rpc::Builder&) const override { }
  void do_read_capnp(craftp::Rpc::Reader&) override { }
  size_t value_;
};

struct rpc_pipeline_fixture {
  // Record values from sent and received messages for validation.
  std::deque<size_t> sent;
  std::deque<size_t> received;

  std::function<void(const std::shared_ptr<const craft::Rpc>&, bool)> send_handler;
  std::function<void(const std::shared_ptr<const craft::Rpc>&)> recv_handler;
  craft::RpcPipeline pipe;
  bool expect_retransmission { false };
  rpc_pipeline_fixture()
    : sent()
    , received()
    , send_handler()
    , recv_handler()
    , pipe()
  {
    send_handler
      = [this](const std::shared_ptr<const craft::Rpc>& rpc, bool is_retrans) {
        BOOST_REQUIRE_EQUAL(expect_retransmission, is_retrans);
        sent.push_back(static_cast<const fake_rpc&>(*rpc).value());
        };
    recv_handler = [this](const std::shared_ptr<const craft::Rpc>& result) {
      received.push_back(static_cast<const fake_rpc&>(*result).value());
    };
  }

  std::shared_ptr<const fake_rpc> make_fake(craft::RpcSeqno seqno, size_t value)
  {
    return std::make_shared<fake_rpc>(seqno, value);
  }
  void call(craft::RpcSeqno seqno, size_t value)
  {
    pipe.call(make_fake(seqno, value), 1, send_handler);
  }

  void result(craft::RpcSeqno seqno, size_t value)
  {
    pipe.result(make_fake(seqno, value), send_handler, recv_handler);
  }

  void restart() { pipe.restart(send_handler); }
};

BOOST_FIXTURE_TEST_CASE(test_rpc_pipeline, rpc_pipeline_fixture)
{
  call(pipe.next_seqno(), 1);
  BOOST_REQUIRE(sent.size() == 1);
  BOOST_REQUIRE(sent[0] == 1);
  result(0, 1);
  BOOST_REQUIRE(received.size() == 1);
  BOOST_REQUIRE(received[0] == 1);
  BOOST_REQUIRE(pipe.size() == 0);
}

BOOST_FIXTURE_TEST_CASE(
  test_rpc_pipeline_empty_after_result, rpc_pipeline_fixture)
{
  call(pipe.next_seqno(), 1);
  BOOST_REQUIRE(sent.size() == 1);
  BOOST_REQUIRE(sent[0] == 1);
  recv_handler = [this](const std::shared_ptr<const craft::Rpc>& result) {
    BOOST_REQUIRE(pipe.size() == 0);
    received.push_back(static_cast<const fake_rpc&>(*result).value());
  };

  result(0, 1);
  BOOST_REQUIRE(received.size() == 1);
  BOOST_REQUIRE(received[0] == 1);
  BOOST_REQUIRE(pipe.size() == 0);
}

BOOST_FIXTURE_TEST_CASE(test_rpc_pipeline_max_length_1, rpc_pipeline_fixture)
{
  pipe.max_depth(1);
  call(0, 1);
  call(1, 2);
  BOOST_REQUIRE(sent.size() == 1);

  result(0, 1);
  BOOST_REQUIRE(sent.size() == 2);
  BOOST_REQUIRE(received.size() == 1);
  result(1, 2);
  BOOST_REQUIRE(received.size() == 2);
}

BOOST_FIXTURE_TEST_CASE(test_rpc_pipeline_max_length_2, rpc_pipeline_fixture)
{
  pipe.max_depth(2);
  call(0, 1);
  call(1, 2);
  BOOST_REQUIRE(sent.size() == 2);
  result(0, 1);
  BOOST_REQUIRE(received.size() == 1);
  result(1, 2);
  BOOST_REQUIRE(received.size() == 2);
}

BOOST_FIXTURE_TEST_CASE(
  test_rpc_pipeline_out_of_order_result, rpc_pipeline_fixture)
{
  call(0, 1);
  call(1, 2);
  BOOST_REQUIRE(sent.size() == 2);

  result(1, 2);
  BOOST_REQUIRE(received.size() == 0);
  result(0, 1);
  BOOST_REQUIRE(received.size() == 2);
}

BOOST_FIXTURE_TEST_CASE(test_rpc_pipeline_restart, rpc_pipeline_fixture)
{
  call(0, 1);
  call(1, 2);
  BOOST_REQUIRE(sent.size() == 2);

  expect_retransmission = true;
  restart();
  BOOST_REQUIRE(sent.size() == 3);

  expect_retransmission = false;
  result(0, 1);
  result(1, 2);
  BOOST_REQUIRE(received.size() == 2);
  BOOST_REQUIRE(received[0] == 1);
  BOOST_REQUIRE(received[1] == 2);
  // Calls which are waiting result are moved back to waiting send
  // at restart so both will be sent twice.
  BOOST_REQUIRE_MESSAGE(
    sent.size() == 4, "sent size " << sent.size() << " not expected 4");
}

BOOST_FIXTURE_TEST_CASE(test_rpc_pipeline_restart_call, rpc_pipeline_fixture)
{
  pipe.max_depth(24);
  call(0, 1);
  call(1, 2);
  BOOST_REQUIRE(sent.size() == 2);

  expect_retransmission = true;
  restart();
  BOOST_REQUIRE(sent.size() == 3);
  call(2, 3);
  BOOST_REQUIRE(sent.size() == 3);

  expect_retransmission = false;
  result(0, 1);
  result(1, 2);
  result(2, 3);
  BOOST_REQUIRE(received.size() == 3);
  BOOST_REQUIRE(received[0] == 1);
  BOOST_REQUIRE(received[1] == 2);
  BOOST_REQUIRE(received[2] == 3);
  BOOST_REQUIRE(sent.size() == 5);
}

/* A default constructed pipeline must not throttle on ordinary requests.
 * The default depth is a fallback for a caller which does not configure
 * one, not a serialization point. */
BOOST_FIXTURE_TEST_CASE(test_rpc_pipeline_default_max_depth, rpc_pipeline_fixture)
{
  static constexpr size_t call_count { 100 };
  for (size_t i { 0 }; i < call_count; ++i) {
    call(pipe.next_seqno(), i);
  }
  BOOST_REQUIRE_EQUAL(sent.size(), call_count);
}

/* reset() must clear the pipeline state but preserve the configured max
 * depth, otherwise the owner of the pipeline silently loses its
 * configuration. */
BOOST_FIXTURE_TEST_CASE(test_rpc_pipeline_reset, rpc_pipeline_fixture)
{
  pipe.max_depth(2);
  call(0, 1);
  call(1, 2);
  BOOST_REQUIRE_EQUAL(sent.size(), 2);

  pipe.reset();
  BOOST_REQUIRE_EQUAL(pipe.size(), 0);
  BOOST_REQUIRE_EQUAL(pipe.depth(), 0);
  BOOST_REQUIRE_EQUAL(pipe.next_seqno(), craft::RpcSeqno { 0 });

  /* Depth of two bytes still in effect: the first two of three one byte
   * calls are sent, the third one is held back. */
  call(0, 3);
  call(1, 4);
  call(2, 5);
  BOOST_REQUIRE_EQUAL(sent.size(), 4);

  /* Results for the new incarnation are delivered in order, which also
   * verifies that the expected result seqno was reset. */
  result(0, 3);
  result(1, 4);
  result(2, 5);
  BOOST_REQUIRE_EQUAL(received.size(), 3);
  BOOST_REQUIRE_EQUAL(received[0], 3);
  BOOST_REQUIRE_EQUAL(received[2], 5);
}

BOOST_FIXTURE_TEST_CASE(
  test_rpc_pipeline_reset_out_of_order_result, rpc_pipeline_fixture)
{
  call(0, 1);
  call(1, 2);
  BOOST_REQUIRE(sent.size() == 2);

  result(1, 2);
  result(0, 1);
  BOOST_REQUIRE(received.size() == 2);
  BOOST_REQUIRE(received[0] == 1);
  BOOST_REQUIRE(received[1] == 2);
}
