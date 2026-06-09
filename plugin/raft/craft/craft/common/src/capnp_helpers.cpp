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

#include "craft/capnp_helpers.hpp"

#ifndef __USE_POSIX
#define __USE_POSIX
#endif
#include <time.h>
#include <iostream>

#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
#include <capnp/pointer-helpers.h>

namespace {
static struct IdHandler : public ::capnp::JsonCodec::Handler<::capnp::Data> {
public:
  IdHandler() = default;
  IdHandler(const IdHandler&) = delete;
  void encode(const ::capnp::JsonCodec&, ::capnp::Data::Reader input,
    ::capnp::JsonValue::Builder output) const override
  {
    auto id = craft::read_id(input);
    output.setString(id.to_string());
  }

  ::capnp::Orphan<::capnp::Data> decode(const ::capnp::JsonCodec&,
    ::capnp::JsonValue::Reader, ::capnp::Orphanage) const override
  {
    throw craft::NotImplementedError {};
  }
} id_handler;

static struct StateIdHandler : public ::capnp::JsonCodec::Handler<::capnp::Data> {
public:
  StateIdHandler() = default;
  StateIdHandler(const IdHandler&) = delete;
  void encode(const ::capnp::JsonCodec&, ::capnp::Data::Reader input,
    ::capnp::JsonValue::Builder output) const override
  {
    auto id = craft::read_state_id(input);
    output.setString(id.to_string());
  }

  ::capnp::Orphan<::capnp::Data> decode(const ::capnp::JsonCodec&,
    ::capnp::JsonValue::Reader, ::capnp::Orphanage) const override
  {
    throw craft::NotImplementedError {};
  }
} state_id_handler;

static struct CreatedAtHandler : public ::capnp::JsonCodec::Handler<::int64_t> {
public:
  CreatedAtHandler() = default;
  CreatedAtHandler(const CreatedAtHandler&) = delete;
  void encode(const ::capnp::JsonCodec&, ::int64_t input,
    ::capnp::JsonValue::Builder output) const override
  {
    // convert input to time string in UTC with nanoseconds precision. The
    // input is the number of nanoseconds since the epoch.
    std::time_t time = input / 1000000000;
    std::tm tm;
    std::tm* tm_ptr = ::gmtime_r(&time, &tm);
    char buffer[64];
    size_t len = std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", tm_ptr);
    (void)std::snprintf(buffer + len, sizeof(buffer) - len, ".%09ld", input % 1000000000);
    output.setString(buffer);
  }

  ::int64_t decode(
    const ::capnp::JsonCodec&, ::capnp::JsonValue::Reader) const override
  {
    throw craft::NotImplementedError {};
  }
} created_at_handler;


static ::capnp::JsonCodec s_json;
} // namespace

void craft::init_field_handlers()
{
  static bool once = false;
  if (once)
    return;
  once = true;
  // Base handlers are initialized, specific handlers are in capnp_handlers.cpp
}

::capnp::JsonCodec& craft::get_json_codec()
{
  return s_json;
}

const ::capnp::JsonCodec::Handler<::capnp::Data>& craft::get_id_handler()
{
  return id_handler;
}

const ::capnp::JsonCodec::Handler<::capnp::Data>& craft::get_state_id_handler()
{
  return state_id_handler;
}

const ::capnp::JsonCodec::Handler<::int64_t>& craft::get_created_at_handler()
{
  return created_at_handler;
}
