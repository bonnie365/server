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

#include "craft/log_observer.hpp"

#include "craft/capnp_helpers.hpp"
#include "craft/compiler.hpp"
#include "craft/endpoints.hpp"
#include "craft/event.hpp"
#include "craft/exception.hpp"
#include "craft/message_frame.hpp"
#include "craft/ptree.hpp"
#include "crc.hpp"

struct craft::LogObserver::EventReader {
  size_t completion(const Streambuf& buffer) const
  {
    if (buffer.size() < sizeof(LogServerFrame)) {
      return sizeof(LogServerFrame) - buffer.size();
    }
    std::array<unsigned char, sizeof(LogServerFrame)> frame_bytes;
    boost::asio::buffer_copy(
      boost::asio::mutable_buffer(frame_bytes.data(), frame_bytes.size()),
      buffer.data());
    LogServerFrame frame;
    if (!deserialize_log_server_frame(frame_bytes.data(), frame)) {
      /* Bad frame CRC; complete the read so the read path can detect
       * the error. Trusting `size` here would be unsafe. */
      return 0;
    }

    if (buffer.size() >= frame_bytes.size() + frame.size) {
      return 0; // Complete
    }
    return frame_bytes.size() + frame.size - buffer.size();
  }

  std::shared_ptr<const Event> read(
    Streambuf& buffer) const
  {

    std::array<unsigned char, sizeof(LogServerFrame)> frame_bytes;
    boost::asio::buffer_copy(
      boost::asio::mutable_buffer(frame_bytes.data(), frame_bytes.size()),
      buffer.data());
    LogServerFrame frame;
    if (!deserialize_log_server_frame(frame_bytes.data(), frame)) {
      throw RuntimeError("Frame CRC mismatch in log server frame");
    }
    if (frame.version != 1) {
      throw RuntimeError("Unsupported log server frame version: "
                        + std::to_string(frame.version));
    }
    uint32_t size = frame.size;
    assert(frame_bytes.size() + size <= buffer.size());
    buffer.consume(frame_bytes.size());

    Buffer buf;
    buf.resize(size);
    boost::asio::buffer_copy(
      boost::asio::mutable_buffer(buf.data(), buf.size()), buffer.data());

    // Validate CRC32C
    craft::crc32c crc;
    crc.process_bytes(buf.data(), size);
    if (crc.checksum() != frame.crc) {
      throw RuntimeError("CRC32C mismatch in log server event");
    }

    return read_helper<craftp::LogServerEvent,
      std::shared_ptr<const Event>>(buf,
      [&buffer, size](auto& reader) {
        auto event_reader = reader.getEvent();
        auto event = craft::read_event(event_reader);
        buffer.consume(size);
        return event;
      }

    );
  }
};


craft::LogObserver::LogObserver(IoService& io_service)
  : io_service_ { io_service }
  , connection_ {}
  , read_buffer_ {}
  , event_reader_ { std::make_unique<EventReader>() }
  , event_handler_ {}
  , error_handler_ {}
{
  LOG_DEBUG_F("log_observer") << "LogObserver created " << this;
  assert(read_buffer_.size() == 0);
}

craft::LogObserver::~LogObserver()
{
  LOG_DEBUG_F("log_observer") << "LogObserver destroyed " << this;
  cancel();
}

void craft::LogObserver::async_connect(
  const Address& address, connect_handler_type connect_handler)
{
  cancel();
  // Clear any remaining data from previous operations
  read_buffer_.consume(read_buffer_.size());
  io_service_.async_connect(address,
    [self = shared_from_this(), connect_handler = std::move(connect_handler)](
      auto ec, auto connection_handle) {
      if (! ec) {
        self->connection_ = connection_handle;
      }
      connect_handler(ec);
    });
}

void craft::LogObserver::async_wait(
  Index initial_position, event_handler_type event_handler)
{
  auto request = std::make_shared<std::string>(endpoint::log);
  *request += "?select=events&";
  *request += "start=" + to_string(initial_position);
  *request += "&v=1";
  const auto cluster_name = io_service_.get_cluster_name();
  if (cluster_name.has_value()) {
    *request += "&cluster_name=" + *cluster_name;
  }
  *request += "\n";

  LOG_DEBUG_F("log_observer") << "Sending request '" << *request << "'";

  connection_->async_write(ConstBuffer(request->data(), request->size()),
    [self = shared_from_this(), request](
      auto ec, auto bytes_transferred) {
      if (ec || bytes_transferred == 0) {
        self->handle_error(ec, "log observe request failed");
        return;
      }
      assert(request->size() == bytes_transferred);
    });
  assert(read_buffer_.size() == 0);
  connection_->async_read_until(read_buffer_, '\n',
    [self = shared_from_this(), event_handler = std::move(event_handler)](
      auto ec, auto bytes_transferred ) {
      if (ec || bytes_transferred == 0) {
        event_handler(ec, nullptr);
        return;
      }
      self->handle_header();
      self->event_handler_ = std::move(event_handler);
      self->handle_event();
    });
}

void craft::LogObserver::handle_header()
{
  std::istream is(&read_buffer_);
  std::string line;
  std::getline(is, line, '\n');
  std::istringstream iss(line);
  LOG_DEBUG_F("log_observer") << "Received header: " << line;
  Ptree result;
  read_json(iss, result);

  if (result.get("status", "error") != "success") {
    std::ostringstream oss;
    oss << "Log request failed: " << result.get("reason", "unknown error");
    handle_error(std::make_error_code(errc::protocol_error), oss.str());
  }
}

void craft::LogObserver::handle_event()
{
  if (! event_handler_) {
    return; // Operation was canceled
  }
  if (paused_) {
    return; // Paused, don't process events or restart read
  }
  if (event_reader_->completion(read_buffer_)) {
    if (connection_) {
      restart_read();
    }
    return;
  }
  do {
    auto event = read_event();
    event_handler_(craft::error_code(), event);
  } while (connection_ && !paused_ &&
           event_reader_->completion(read_buffer_) == 0);

  if (connection_ && !paused_) {
    restart_read();
  } else if (!connection_) {
    event_handler_ = nullptr;
  }
}

std::shared_ptr<const craft::Event>
craft::LogObserver::read_event()
{
  return event_reader_->read(read_buffer_);
}

void craft::LogObserver::restart_read()
{
  connection_->async_read(
    read_buffer_,
    [self = shared_from_this()](auto ec, auto bytes_transferred) -> size_t {
      if (ec || bytes_transferred == 0) {
        if (self->event_handler_) {
          self->event_handler_(ec, nullptr);
        }
        self->event_handler_ = nullptr;
        return 0;
      }
      return self->event_reader_->completion(self->read_buffer_);
    },
    [self = shared_from_this()](auto ec, auto bytes_transferred) {
      if (ec || bytes_transferred == 0) {
        if (self->event_handler_) {
          self->event_handler_(ec, nullptr);
        }
        self->event_handler_ = nullptr;
        return;
      }
      self->handle_event();
    });
}

void craft::LogObserver::error_handler(error_handler_type error_handler)
{
  error_handler_ = std::move(error_handler);
}

void craft::LogObserver::handle_error(
  const craft::error_code& ec, const std::string& message)
{
  if (error_handler_) {
    error_handler_(ec, message);
  } else {
    std::ostringstream oss;
    if (ec) {
      oss << ec.message() << ": ";
    }
    oss << message;
    throw RuntimeError(oss.str());
  }
}

void craft::LogObserver::pause()
{
  LOG_DEBUG_F("log_observer") << "LogObserver paused " << this;
  paused_ = true;
}

void craft::LogObserver::resume()
{
  LOG_DEBUG_F("log_observer") << "LogObserver resumed " << this;

  if (!paused_) {
    return; // Not paused, nothing to do
  }

  paused_ = false;

  // Deliver any buffered events and restart reading via io_service::post
  if (event_handler_ && connection_) {
    io_service_.post([self = shared_from_this()](const auto& ec) {
      if (ec) {
        self->handle_error(ec, "log observer resume failed");
        return;
      }
      self->handle_event();
    });
  }
}

bool craft::LogObserver::is_paused() const
{
  return paused_;
}

void craft::LogObserver::cancel()
{
  if (connection_) {
    connection_->cancel();
    connection_.reset();
  }
  paused_ = false;
}
