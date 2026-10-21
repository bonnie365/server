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

#include "async_stream_socket.hpp"

#include "cluster_io_service_impl.hpp" // protocol_from_system_type()

#include "craft/exception.hpp"

#include <boost/asio/buffers_iterator.hpp>
#include <boost/asio/post.hpp>

#include <cassert>
#include <cerrno>

#include <sys/socket.h>

craft::AsyncStreamSocket::AsyncStreamSocket(boost::asio::io_context& ios)
  : socket_ { ios }
  , stream_ {}
  , stream_id_ { "(not connected)" }
  , connect_waited_ { true }
  , active_read_ { false }
  , read_error_reported_ { false }
  , write_error_reported_ { false }
  , write_buffer_ {}
{
}

craft::AsyncStreamSocket::~AsyncStreamSocket()
{
  if (is_open()) {
    craft::log_warn() << "Unreleased socket";
    assert(0);
    release();
  }
  LOG_DEBUG_F("async_stream_socket") << *this << " dtor";
}

void craft::AsyncStreamSocket::assign(std::unique_ptr<ClusterIoStream> stream)
{
  if (! stream) {
    /* Throw rather than assert: release() returns a null stream for a socket
     * which has already been released, and in a release build the assert
     * would turn that into a null dereference below. */
    CRAFT_THROW_ERROR(
      RuntimeError, "Cannot assign a null stream to AsyncStreamSocket");
  }
  LOG_DEBUG_F("async_stream_socket") << *this << " assign boost stream " << stream->log_id();
  stream_ = std::move(stream);
  stream_id_ = stream_->log_id();
  int protocol = stream_->protocol();
  if (protocol == AF_INET || protocol == AF_INET6) {
    socket_.assign(protocol_from_system_type(protocol), stream_->native().get());
  } else if (protocol == AF_UNIX) {
    socket_.assign(boost::asio::local::stream_protocol(), stream_->native().get());
  } else {
    throw std::runtime_error("Unsupported protocol type in AsyncStreamSocket::assign");
  }
}

std::unique_ptr<craft::ClusterIoStream>
craft::AsyncStreamSocket::release() noexcept
{
  LOG_DEBUG_F("async_stream_socket") << *this << " release stream";
  /* Must not throw: release() is called from destructors (see
   * ~AsyncStreamSocket(), ClusterIoService::connection_handle and
   * TcpConnection::close()). Boost reports bad_descriptor for a socket
   * which was never assigned or has already been released, which is not an
   * error here - there is simply no descriptor to hand back. */
  boost::system::error_code ec;
  socket_.release(ec);
  if (ec) {
    LOG_DEBUG_F("async_stream_socket")
      << *this << " release on a socket that is not open: " << ec.message();
  }
  return std::move(stream_);
}

void craft::AsyncStreamSocket::handle_connected(
  HandshakeCompletionHandlerType handshake_completion_handler)
{
  auto status = stream_->client_handshake();
  using Status = ClusterIoStream::Status;
  LOG_DEBUG_F("async_stream_socket") << *this << " client_handshake: " << status;
  switch (status) {
  case Status::success:
    handshake_completion_handler(ErrorCode {});
    break;
  case Status::want_read:
  case Status::want_write: {
    auto wait
      = status == Status::want_read ? socket_.wait_read : socket_.wait_write;
    LOG_DEBUG_F("async_stream_socket")
      << *this << " handle_connected() async_wait "
      << (wait == socket_.wait_read ? "READ" : "WRITE");
    socket_.async_wait(wait,
      [self = get_shared(),
        handshake_completion_handler = std::move(handshake_completion_handler)](
        const auto& ec) {
        if (!self->stream_) {
          return;
        }
        if (ec) {
          handshake_completion_handler(ec);
          return;
        }
        self->handle_connected(std::move(handshake_completion_handler));
      });
    break;
  }
  case Status::eof:
    handshake_completion_handler(make_system_error_code(ECONNRESET));
    break;
  case Status::error:
    handshake_completion_handler(stream_->last_error());
    break;
  }
}

/* A failed non-blocking connect also makes the socket writable. The outcome
 * of the connect is in SO_ERROR. */
static craft::ErrorCode connect_result(
  const craft::ClusterIoStream::NativeHandle& fd) noexcept
{
  int err = 0;
  socklen_t len = sizeof(err);
  if (fd.getsockopt(SOL_SOCKET, SO_ERROR, &err, &len) != 0) {
    err = errno;
  }
  return err ? craft::make_system_error_code(err) : craft::ErrorCode {};
}

void craft::AsyncStreamSocket::wait_connected(
  ConnectCompletionHandlerType&& connect_completion_handler,
  HandshakeCompletionHandlerType&& handshake_completion_handler)
{
  LOG_DEBUG_F("async_stream_socket") << *this << " wait_connected() async_wait WRITE";
  socket_.async_wait(socket_.wait_write,
    [self = get_shared(),
      connect_completion_handler = std::move(connect_completion_handler),
      handshake_completion_handler = std::move(handshake_completion_handler)](
      const auto& ec) {
      if (!self->stream_) {
        return;
      }
      self->connect_waited_ = true;
      const ErrorCode connect_ec
        = ec ? ErrorCode(ec) : connect_result(self->stream_->native());
      LOG_DEBUG_F("async_stream_socket")
        << self << " connect result: " << connect_ec.message();
      connect_completion_handler(connect_ec);
      if (connect_ec) {
        return;
      }
      self->handle_connected(std::move(handshake_completion_handler));
    });
}

void craft::AsyncStreamSocket::handle_accepted(
  HandshakeCompletionHandlerType handshake_completion_handler)
{
  auto status = stream_->server_handshake();
  LOG_DEBUG_F("async_stream_socket") << *this << " handle_accepted " << status;
  using Status = ClusterIoStream::Status;
  switch (status) {
  case Status::success:
    handshake_completion_handler(ErrorCode {});
    break;
  case Status::want_read:
  case Status::want_write: {
    auto wait
      = status == Status::want_read ? socket_.wait_read : socket_.wait_write;
    LOG_DEBUG_F("async_stream_socket")
      << *this << " handle_accepted() async_wait "
      << (wait == socket_.wait_read ? "READ" : "WRITE");
    socket_.async_wait(wait,
      [self = get_shared(),
        handshake_completion_handler = std::move(handshake_completion_handler)](
        const auto& ec) {
        if (!self->stream_) {
          return;
        }
        if (ec) {
          handshake_completion_handler(ec);
          return;
        }
        self->handle_accepted(std::move(handshake_completion_handler));
      });
    break;
  }
  case Status::eof:
    handshake_completion_handler(make_system_error_code(ECONNRESET));
    break;
  case Status::error:
    handshake_completion_handler(stream_->last_error());
    break;
  }
}

void craft::AsyncStreamSocket::wait_accepted(
  HandshakeCompletionHandlerType&& handshake_completion_handler)
{
  LOG_DEBUG_F("async_stream_socket") << *this << " wait_accepted() async_wait WRITE";
  socket_.async_wait(socket_.wait_write,
    [self = get_shared(),
      handshake_completion_handler = std::move(handshake_completion_handler)](
      const auto& ec) {
      if (!self->stream_) {
        return;
      }
      LOG_DEBUG_F("async_stream_socket") << self << " accepted";
      self->connect_waited_ = true;
      if (ec) {
        handshake_completion_handler(ec);
        return;
      }
      self->handle_accepted(std::move(handshake_completion_handler));
    });
}

void craft::AsyncStreamSocket::handle_async_read(Streambuf& buf,
  CompletionHandlerType completion_handler, HandlerType read_handler,
  size_t total_transferred)
{
  const auto result = stream_->read(buf);
  using Status = ClusterIoStream::Status;
  total_transferred += result.bytes_transferred;

  LOG_DEBUG_F("async_stream_socket")
    << *this << " handle_async_read: " << result.status;
  switch (result.status) {
  case Status::success: {
    LOG_DEBUG_F("async_stream_socket")
      << *this << " handle_async_read success, total_transferred "
      << total_transferred;
    size_t more_bytes = completion_handler(ErrorCode {}, total_transferred);
    if (more_bytes > 0) {
      do_async_read(buf, std::move(completion_handler), std::move(read_handler),
        total_transferred);
    } else {
      active_read_ = false;
      read_handler(ErrorCode {}, total_transferred);
    }
    break;
  }
  case Status::want_read:
  case Status::want_write: {
    auto wait = result.status == Status::want_read ? socket_.wait_read
                                                   : socket_.wait_write;
    LOG_DEBUG_F("async_stream_socket")
      << *this << " handle_async_read() async_wait "
      << (wait == socket_.wait_read ? "READ: " : "WRITE: ") << result.status
      << ", total_transferred " << total_transferred;
    socket_.async_wait(wait,
      [self = get_shared(), buf_ref = std::ref(buf),
        completion_handler = std::move(completion_handler),
        read_handler = std::move(read_handler),
        total_transferred](const auto& ec) {
        if (!self->stream_) {
          return; /* Closed and abandoned by the owner */
        }

        if (ec) {
          completion_handler(ec, 0);
          read_handler(ec, 0);
          return;
        }
        self->handle_async_read(buf_ref.get(), std::move(completion_handler),
          std::move(read_handler), total_transferred);
      });
    break;
  }
  case ClusterIoStream::Status::eof: {
    LOG_DEBUG_F("async_stream_socket") << *this << " eof";
    active_read_ = false;
    completion_handler(ErrorCode {}, 0);
    read_handler(ErrorCode {}, 0);
    read_error_reported_ = true;
    break;
  }
  case ClusterIoStream::Status::error: {
    active_read_ = false;
    const auto error = stream_->last_error();
    LOG_DEBUG_F("async_stream_socket")
      << *this << " error " << error << " " << error.message();
    completion_handler(error, 0);
    read_handler(error, 0);
    read_error_reported_ = true;
    break;
  }
  }
}

void craft::AsyncStreamSocket::do_async_read(Streambuf& buf,
  CompletionHandlerType completion_handler, HandlerType read_handler,
  size_t total_transferred)
{
  LOG_DEBUG_F("async_stream_socket")
    << *this << " do_async_read() async_wait READ";
  socket_.async_wait(socket_.wait_read,
    [self = get_shared(), buf_ref = std::ref(buf),
      completion_handler = std::move(completion_handler),
      read_handler = std::move(read_handler),
      total_transferred](const auto& ec) {
      if (!self->stream_) {
        return; /* Closed and abandoned by the owner */
      }

      if (ec) {
        LOG_DEBUG_F("async_stream_socket")
          << self << " async read handler " << ec;
        self->active_read_ = false;
        completion_handler(ec, 0);
        read_handler(ec, 0);
        return;
      }
      self->handle_async_read(buf_ref.get(), std::move(completion_handler),
        std::move(read_handler), total_transferred);
    });
}

void craft::AsyncStreamSocket::async_read(Streambuf& buf,
  CompletionHandlerType&& completion_handler, HandlerType&& read_handler)
{
  LOG_DEBUG_F("async_stream_socket") << *this << " async_read";
  assert(connect_waited_);
  assert(!active_read_);
  assert(!read_error_reported_);
  active_read_ = true;
  do_async_read(buf, std::move(completion_handler), std::move(read_handler), 0);
}

static size_t async_read_until_completion_condition(
  const craft::Streambuf& buf, char delim)
{
  const auto buffers = buf.data();
  for (auto c = boost::asio::buffers_begin(buffers);
       c != boost::asio::buffers_end(buffers); ++c) {
    if (*c == delim) {
      return 0;
    }
  }
  /* Handshake messages are relatively short, read in small increments.*/
  return 64;
}

void craft::AsyncStreamSocket::async_read_until(
  Streambuf& buf, char delim, HandlerType&& read_handler)
{
  LOG_DEBUG_F("async_stream_socket") << *this << " async_read_until";
  assert(connect_waited_);
  assert(!active_read_);
  assert(!read_error_reported_);
  active_read_ = true;
  do_async_read(
    buf,
    [buf_ref = std::ref(buf), delim](const auto&, auto) -> size_t {
      return async_read_until_completion_condition(buf_ref.get(), delim);
    },
    std::move(read_handler), 0);
}

void craft::AsyncStreamSocket::continue_async_write(
  VariantSocket::wait_type wait, HandlerType write_handler,
  size_t total_transferred)
{
  socket_.async_wait(wait,
    [self = get_shared(), write_handler = std::move(write_handler),
      total_transferred](const auto& ec) {
      if (!self->stream_) {
        return; /* Closed and abandoned by the owner */
      }
      if (ec) {
        LOG_DEBUG_F("async_stream_socket")
          << self.get() << " continue_async_write handler " << ec;
        self->write_buffer_.reset();
        write_handler(ec, 0);
        self->write_error_reported_ = true;
        return;
      }
      self->handle_async_write(std::move(write_handler), total_transferred);
    });
}

void craft::AsyncStreamSocket::finish_write(bool defer, error_code ec,
  size_t bytes_transferred, HandlerType write_handler)
{
  if (defer) {
    /* Defer the handler invocation so that it never runs reentrantly from
     * within async_write(). */
    boost::asio::post(socket_.get_io_context(),
      [self = get_shared(), write_handler = std::move(write_handler), ec,
        bytes_transferred]() { write_handler(ec, bytes_transferred); });
  } else {
    write_handler(ec, bytes_transferred);
  }
}

void craft::AsyncStreamSocket::process_write_result(
  ClusterIoStream::Status status, HandlerType write_handler,
  size_t total_transferred, bool defer)
{
  using Status = ClusterIoStream::Status;
  switch (status) {
  case Status::success:
    if (write_buffer_.size() == 0) {
      const size_t bytes_transferred = write_buffer_.bytes_consumed();
      LOG_DEBUG_F("async_stream_socket")
        << *this << " write complete, transferred " << bytes_transferred;
      assert(bytes_transferred == total_transferred);
      write_buffer_.reset();
      finish_write(defer, make_system_error_code(0), bytes_transferred,
        std::move(write_handler));
    } else {
      LOG_DEBUG_F("async_stream_socket")
        << *this << " short write, transferred " << total_transferred
        << " remaining " << write_buffer_.size();
      continue_async_write(
        socket_.wait_write, std::move(write_handler), total_transferred);
    }
    break;
  case Status::want_read:
  case Status::want_write: {
    const auto wait = status == Status::want_read ? socket_.wait_read
                                                  : socket_.wait_write;
    LOG_DEBUG_F("async_stream_socket")
      << *this << " write blocked, wait "
      << (wait == socket_.wait_read ? "READ" : "WRITE") << ", transferred "
      << total_transferred;
    continue_async_write(wait, std::move(write_handler), total_transferred);
    break;
  }
  case Status::eof:
    LOG_DEBUG_F("async_stream_socket") << *this << " write eof";
    finish_write(
      defer, make_system_error_code(ECONNRESET), 0, std::move(write_handler));
    break;
  case Status::error: {
    const auto error = stream_->last_error();
    LOG_DEBUG_F("async_stream_socket") << *this << " write error " << error;
    write_buffer_.reset();
    write_error_reported_ = true;
    finish_write(defer, error, 0, std::move(write_handler));
    break;
  }
  }
}

void craft::AsyncStreamSocket::handle_async_write(
  HandlerType write_handler, size_t total_transferred)
{
  const auto result = stream_->write(write_buffer_);
  write_buffer_.consume(result.bytes_transferred);
  total_transferred += result.bytes_transferred;
  /* Resuming an in-flight transfer from within an async_wait completion, so
   * the terminal handler call is not reentrant and need not be deferred. */
  process_write_result(
    result.status, std::move(write_handler), total_transferred, false);
}

void craft::AsyncStreamSocket::do_async_write(HandlerType write_handler)
{
  if (!stream_) {
    /* Socket already closed and abandoned by the owner; fail the write
     * instead of dereferencing the released stream. */
    LOG_DEBUG_F("async_stream_socket")
      << *this << " do_async_write: no stream, socket closed";
    write_buffer_.reset();
    write_error_reported_ = true;
    finish_write(
      true, make_system_error_code(ENOTCONN), 0, std::move(write_handler));
    return;
  }
  /* Attempt the first write synchronously so that data transfer can start
   * immediately when the send buffer has free space, avoiding an extra
   * wait-for-writable system call on the common path. The terminal handler
   * invocation is deferred (defer=true) to preserve the contract that
   * write_handler is never called reentrantly from within async_write(). */
  const auto result = stream_->write(write_buffer_);
  write_buffer_.consume(result.bytes_transferred);
  LOG_DEBUG_F("async_stream_socket")
    << *this << " do_async_write sync write " << result.status
    << " transferred " << result.bytes_transferred;
  process_write_result(
    result.status, std::move(write_handler), result.bytes_transferred, true);
}

void craft::AsyncStreamSocket::async_write(
  const ConstBuffer& buffer, HandlerType&& write_handler)
{
  LOG_DEBUG_F("async_stream_socket")
    << *this << " async_write ConstBuffer[" << buffer.size() << ']';
  assert(connect_waited_);
  /* Must have completed previous write */
  assert(write_buffer_.size() == 0);
  assert(!write_error_reported_);
  write_buffer_.append(buffer);
  do_async_write(write_handler);
}

void craft::AsyncStreamSocket::async_write(
  const ConstBufferSequence& cbs, HandlerType&& write_handler)
{
  LOG_DEBUG_F("async_stream_socket")
    << *this << " async_write ConstBufferSequence[" << cbs.size() << ']';
  assert(connect_waited_);
  assert(write_buffer_.size() == 0);
  assert(!write_error_reported_);
  write_buffer_ = cbs;
  do_async_write(write_handler);
}

bool craft::AsyncStreamSocket::is_open() const
{
  return socket_.is_open();
}

void craft::AsyncStreamSocket::cancel() noexcept
{
  LOG_DEBUG_F("async_stream_socket") << *this << " cancel";
  /* Cancelling a socket which is not open has nothing to cancel. Owners call
   * this while tearing down (LogObserver::cancel(), LogServer::close(),
   * SstClient::close()) where the socket may already have been released. */
  boost::system::error_code ec;
  socket_.cancel(ec);
  if (ec) {
    LOG_DEBUG_F("async_stream_socket")
      << *this << " cancel on a socket that is not open: " << ec.message();
  }
}

std::optional<craft::Address>
craft::AsyncStreamSocket::local_address() const noexcept
{
  return stream_ ? stream_->local_address() : std::nullopt;
}

std::optional<craft::Address>
craft::AsyncStreamSocket::remote_address() const noexcept
{
  return stream_ ? stream_->remote_address() : std::nullopt;
}

void craft::AsyncStreamSocket::print(std::ostream& os) const noexcept
{
  os << this;
  if (stream_) os << ' ' << stream_id_;
}
