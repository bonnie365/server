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

/** @file capnp_helpers.hpp
 *
 * Helper methods to convert Craft types from/to Capnp representation.
 */

#ifndef CRAFT_CAPNP_HELPERS_HPP
#define CRAFT_CAPNP_HELPERS_HPP

#include "craft/buffered_output_stream.hpp"
#include "craft/const_buffer.hpp"
#include "craft/exception.hpp"
#include "craft/id.hpp"
#include "craft/state_id.hpp"
#include "leader_info.hpp"

#include <cstddef>
#include <sstream>

#include "protocol.capnp.h"

#include <capnp/common.h>
#include <capnp/compat/json.h>

#include <capnp/message.h>
#include <capnp/pretty-print.h>
#include <capnp/serialize.h>
#include <capnp/serialize-packed.h>
#include <kj/io.h>

namespace craft {

/* Wire-message limit and capnp framing reserve.
 * Sized to match Galera's 2 GiB writeset cap. Both
 * FlatMessageReader and PackedMessageReader pass the derived
 * traversal limit via ReaderOptions so capnp accepts these sizes. */
inline constexpr size_t max_message_payload_bytes
  = 2ull * 1024 * 1024 * 1024;
inline constexpr size_t message_framing_reserve_bytes
  = 1ull * 1024 * 1024;
inline constexpr size_t reader_default_traversal_limit_in_words
  = max_message_payload_bytes / sizeof(::capnp::word);

inline ::capnp::ReaderOptions default_reader_options()
{
  ::capnp::ReaderOptions opts;
  opts.traversalLimitInWords = reader_default_traversal_limit_in_words;
  return opts;
}


/** Helper method to init capnp field handlers. */
template <class RpcType, class HandlerType>
void add_capnp_field_handler(
  ::capnp::JsonCodec& json, const char* field_name, const HandlerType& handler)
{
  json.addFieldHandler(
    ::capnp::StructSchema::from<RpcType>().getFieldByName(field_name), 
    const_cast<HandlerType&>(handler));
}


/** Initialize custom field handlers for Event and Rpc types. */
void init_field_handlers();

/** Initialize server-specific capnp handlers. */
void init_server_capnp_handlers();

/** Get global JsonCodec signleton object. */
::capnp::JsonCodec& get_json_codec();

/** Get server-specific JsonCodec object. */
::capnp::JsonCodec& get_server_capnp_codec();

/** Get ID handler for field processing. */
const ::capnp::JsonCodec::Handler<::capnp::Data>& get_id_handler();

/** Get State ID handler for field processing. */
const ::capnp::JsonCodec::Handler<::capnp::Data>& get_state_id_handler();

/** Get CreatedAt handler for field processing. */
const ::capnp::JsonCodec::Handler<::int64_t>& get_created_at_handler();


static inline kj::ArrayPtr<const kj::byte> id_reader(const Id& id)
{
  return kj::ArrayPtr<const kj::byte>(
    reinterpret_cast<const kj::byte*>(id.data()), id.data_size());
}

static inline kj::ArrayPtr<const kj::byte> data_reader(const ConstBuffer& buf)
{
  return kj::ArrayPtr<const kj::byte>(
    reinterpret_cast<const kj::byte*>(buf.data()), buf.size());
}

static inline kj::ArrayPtr<const kj::byte> data_reader(
  const std::vector<std::byte>& buf)
{
  return kj::ArrayPtr<const kj::byte>(
    reinterpret_cast<const kj::byte*>(buf.data()), buf.size());
}

static inline kj::ArrayPtr<const kj::byte> state_id_reader(
  const StateId& state_id)
{
  return data_reader({ state_id.data(), state_id.size() });
}

static inline Id read_id(const ::capnp::Data::Reader& reader)
{
  if (reader.size() == 0) return Id {};
  /* Validate at the wire boundary so an oversized peer-supplied Id
   * field surfaces an error that points at deserialization rather
   * than a generic length error from inside the Id constructor. The
   * constructor enforces the same bound as a backstop. */
  if (reader.size() > Id::max_size) {
    std::ostringstream oss;
    oss << "Id field in capnp message has size " << reader.size()
        << ", maximum is " << Id::max_size;
    throw InvalidArgument(oss.str());
  }
  return Id { &reader[0], reader.size() };
}

static inline StateId read_state_id(const ::capnp::Data::Reader& reader)
{
  if (reader.size() == 0) return StateId {};
  return StateId { &reader[0], reader.size() };
}

static inline ConstBuffer read_data(const ::capnp::Data::Reader& reader)
{
  if (reader.size() == 0)
    return ConstBuffer {};
  return ConstBuffer { reinterpret_cast<const Byte*>(reader.begin()),
    reader.size() };
}

static inline std::vector<std::byte> read_data_vector(
  const ::capnp::Data::Reader& reader)
{
  if (reader.size() == 0)
    return {};
  return std::vector<std::byte> { reinterpret_cast<const std::byte*>(reader.begin()),
    reinterpret_cast<const std::byte*>(reader.end()) };
}

static inline void write_leader_info(
  const LeaderInfo& leader, craftp::LeaderInfo::Builder& builder)
{
  builder.setId(id_reader(leader.id()));
  auto address_builder = builder.getAddress();
  address_builder.setIp(leader.address().ip().to_string());
  address_builder.setPort(leader.address().port());
  builder.setTerm(leader.term().get());
}

static inline LeaderInfo read_leader_info(
  const craftp::LeaderInfo::Reader& reader)
{
  return LeaderInfo { read_id(reader.getId()),
    Address { reader.getAddress().getIp(), reader.getAddress().getPort() },
    reader.getTerm() };
}

struct MessageBuildStrategy {
  virtual ~MessageBuildStrategy() noexcept(false) { }
  /** Return initialized MessageBuilder object. */
  virtual ::capnp::MessageBuilder& message() = 0;
  virtual void write_message(BufferedOutputStream& os) = 0;
};

class FlatMessageBuilder : public MessageBuildStrategy {
public:
  FlatMessageBuilder()
    : words_ {}
    , message_ { ::kj::ArrayPtr<::capnp::word> { words_, 128 } }
  {
  }
  ::capnp::MessageBuilder& message() override { return message_; }
  void write_message(BufferedOutputStream& os) override
  {
    ::capnp::writeMessage(os, message_);
  }

private:
  /* We assume that most of the mssages are small enough to
   * fit in 1024 bytes. Allocate first 1024 segment from stack
   * to avoid frequent memory allocations when serializing */
  ::capnp::word words_[128];
  ::capnp::MallocMessageBuilder message_;
};

class PackedMessageBuilder : public MessageBuildStrategy {
public:
  PackedMessageBuilder()
    : words_ {}
    , message_ { ::kj::ArrayPtr<::capnp::word> { words_, 128 } }
  {
  }
  ::capnp::MessageBuilder& message() override { return message_; }
  void write_message(BufferedOutputStream& os) override
  {
    ::capnp::writePackedMessage(os, message_);
  }

private:
  /* We assume that most of the mssages are small enough to
   * fit in 1024 bytes. Allocate first 1024 segment from stack
   * to avoid frequent memory allocations when serializing */
  ::capnp::word words_[128];
  ::capnp::MallocMessageBuilder message_;
};
/**
 * Serialize into output stream with packing.
 *
 * Template params
 * Capnp - capnp protocol class
 * F - Func type to write with, must take Capnp::Builder& as argument
 *
 * @param os Buffered output stream to write into.
 * @param write_func Function to build the object with Builder.
 */
template <class Capnp, class F>
void write_helper(BufferedOutputStream& os, const F& write_func,
  MessageBuildStrategy& message_builder)
{
  auto builder = message_builder.message().initRoot<Capnp>();
  write_func(builder);
  message_builder.write_message(os);
}

template <class Capnp, class F>
void flat_write_helper(BufferedOutputStream& os, const F& write_func)
{
  FlatMessageBuilder builder;
  write_helper<Capnp, F>(os, write_func, builder);
}

template <class Capnp, class F>
void packed_write_helper(BufferedOutputStream& os, const F& write_func)
{
  PackedMessageBuilder builder;
  write_helper<Capnp, F>(os, write_func, builder);
}

struct MessageReadStrategy {
  virtual ~MessageReadStrategy() noexcept(false) { }
  virtual ::capnp::MessageReader& message() = 0;
};

class FlatMessageReader : public MessageReadStrategy {
public:
  /* Wrap the input as a byte stream and feed it through
   * InputStreamMessageReader so capnp performs word-alignment and
   * framing validation itself and throws on a malformed input.
   */
  FlatMessageReader(const ConstBuffer& buf)
    : words_ {}
    , is_ { kj::ArrayPtr<const kj::byte> {
        reinterpret_cast<const kj::byte*>(buf.data()), buf.size() } }
    , message_ { is_, default_reader_options(),
      ::kj::ArrayPtr<::capnp::word> { words_, 128 } }
  {
  }
  ::capnp::MessageReader& message() override { return message_; }

private:
  ::capnp::word words_[128];
  ::kj::ArrayInputStream is_;
  ::capnp::InputStreamMessageReader message_;
};

class PackedMessageReader : public MessageReadStrategy {
public:
  PackedMessageReader(const ConstBuffer& buf)
    : words_ {}
    , is_ { kj::ArrayPtr<const kj::byte> {
        reinterpret_cast<const kj::byte*>(buf.data()), buf.size() } }
    , message_ { is_, default_reader_options(),
      ::kj::ArrayPtr<::capnp::word> { words_, 128 } }
  {
  }
  ::capnp::MessageReader& message() override { return message_; }

private:
  ::capnp::word words_[128];
  ::kj::ArrayInputStream is_;
  ::capnp::PackedMessageReader message_;
};

template <class Capnp, class R, class F>
R read_helper(const F& read_func, MessageReadStrategy& message_reader)
{
  auto reader = message_reader.message().getRoot<Capnp>();
  return read_func(reader);
}

/**
 * Deserialize an object from buffer.
 *
 * Template params
 * - Capnp - capnp protocol class
 * - R - Return value type
 * - F - Function to read with, must take Capnp::Reader&
 *        as argument and return R
 *
 * @param buf Buffer to read from.
 * @param read_func Function to do the reading from reader object.
 */
template <class Capnp, class R, class F>
R read_helper(const ConstBuffer& buf, const F& read_func)
{
  PackedMessageReader reader { buf };
  return read_helper<Capnp, R, F>(read_func, reader);
}

template <class Capnp, class F>
void flat_handle_helper(const ConstBuffer& buf, const F& handle_func)
{
  FlatMessageReader reader{buf};
  handle_func(reader.message().getRoot<Capnp>());
}

/**
 * Read message and pass root reader to handle_func. The handle_func
 * must have signature void(Capnp::Reader).
 */
template <class Capnp, class F>
void handle_helper(const ConstBuffer& buf, const F& handle_func)
{
  PackedMessageReader reader { buf };
  handle_func(reader.message().getRoot<Capnp>());
}

/** Pretty print with global JsonCodec. */
template <class Capnp, class F>
void pretty_print_helper(std::ostream& os, const F& write_func)
{
  ::capnp::JsonCodec& json = get_json_codec();
  pretty_print_helper<Capnp, F>(os, write_func, json);
}

/** Pretty print with custom JsonCodec.  */
template <class Capnp, class F>
void pretty_print_helper(
  std::ostream& os, const F& write_func, ::capnp::JsonCodec& json)
{
  ::capnp::word words[128];
  memset(words, 0, sizeof(words));
  ::kj::ArrayPtr<::capnp::word> first_segment { words, 128 };
  ::capnp::MallocMessageBuilder message { first_segment };
  auto builder = message.initRoot<Capnp>();
  write_func(builder);
  auto str = json.encode(builder.asReader());
  os << str.cStr();
}


} // namespace craft

#endif // CRAFT_CAPNP_HELPERS_HPP
