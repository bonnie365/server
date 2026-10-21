/*
 * Copyright (C) 2025,2026 MariaDB plc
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

#ifndef CRAFT_ASYNC_STREAM_SOCKET_HPP
#define CRAFT_ASYNC_STREAM_SOCKET_HPP

#include "craft/const_buffer.hpp"
#include "craft/io_service.hpp"
#include "craft/streambuf.hpp"
#include "craft/variant_socket.hpp"

#include "craft/cluster_io_stream.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <memory>
#include <string>

namespace craft {
/** class AsyncStreamSocket
 * This class wraps asio::ip::tcp::socket and ClusterIoStream into single class
 * which can be used within asio::io_context reactor loop to perform
 * asynchronous reads and writes from the stream.
 */
class AsyncStreamSocket {
public:
  using CompletionHandlerType
    = IoService::connection_handle::completion_handler_type;
  using HandlerType = IoService::connection_handle::handler_type;
  using ConnectCompletionHandlerType
    = std::function<void(const error_code& ec)>;
  using HandshakeCompletionHandlerType
    = std::function<void(const error_code& ec)>;

  AsyncStreamSocket(boost::asio::io_context& ios);

  virtual ~AsyncStreamSocket();

  /** Assign a ClusterIoStream to the AsyncStreamSocket.
   *
   * The ownership of the ClusterIoStream is transferred to the AsyncStreamSocket
   * object.
   *
   * @param stream Unique_ptr to the ClusterIoStream
   *
   * @throw RuntimeError if @p stream is null or has an unsupported protocol.
   */
  void assign(std::unique_ptr<ClusterIoStream> stream);

  /** Release ClusterIoStream from the AsyncStreamSocket. The ownership of the
   * ClusterIoStream is transferred to the caller.
   *
   * Safe to call on a socket which was never assigned or has already been
   * released; a null stream is returned in that case. Called from
   * destructors, must not throw.
   *
   * @return Unique_ptr to the ClusterIoStream, null if there is none
   */
  std::unique_ptr<ClusterIoStream> release() noexcept;

  /**
   * Wait until connecting socket becomes connected.
   * The @p connect_completion_handler will be called when the connect
   * completes, with an error code if the connect failed.
   * The @p handshake_completion_handler will be called when the handshake
   * of the underlying transport is completed.
   */
  void wait_connected(ConnectCompletionHandlerType&& connect_completion_handler,
    HandshakeCompletionHandlerType&& handshake_completion_handler);

  /**
   * Wait until accepted socket becomes connected.
   * The @p handshake_completion_handler will be called when the handshake of
   * the underlying transport is completed.
   */
  void wait_accepted(
    HandshakeCompletionHandlerType&& handshake_completion_handler);

  /** Initiate an asynchronous read.
   *
   * @param buf Streambuf used as an input buffer. The caller must ensure that
   * the object lifetime exceeds to asynchronous operation lifetime
   * @param completion_handler A handler to be called to check whether the
   * transfer is deemed complete. Must return zero when the transfer is
   * complete, otherwise non-zero to continue the transfer.
   * @param read_handler Read handler will be called when the transfer is
   * deemed complete by @p completion_handler.
   */
  void async_read(Streambuf& buf, CompletionHandlerType&& completion_handler,
    HandlerType&& read_handler);

  /** Initiate an asynchronous read.
   * The read completes once @p delim is encountered in the input stream.
   * @param buf Streambuf used as an input buffer. The caller must ensure that
   * the object lifetime exceeds to asynchronous operation lifetime
   * @param read_handler Handler to be called when the transfer is complete.
   */
  void async_read_until(Streambuf& buf, char delim, HandlerType&& read_handler);

  /** Initiate an asynchronous write operation to write contents of
   * @p buffer into stream. Handler @p write_handler will be
   * called once the transfer is over or an error occurs. The @p buffer
   * is transferred completely, partial successful transfers do not occur.
   * @param buf ConstBuffer to write into the stream. The caller must ensure
   * that the lifetime of buffer exceeds the lifetime of the transfer operation.
   * @param write_handler Hanled which is called when the transfer completes
   * or an error occurs.
   */
  void async_write(const ConstBuffer& buffer, HandlerType&& write_handler);

  /** Initiate an asynchronous write operation to write contents of
   * @p cbs into stream. Handler @p write_handler will be
   * called once the transfer is over or an error occurs. The @p cbs
   * is transferred completely unless an error occurs, partial successful
   * transfers do not occur.
   * @param cbs ConstBufferSequence to write into the stream. The caller must
   * ensure that the lifetime of buffer exceeds the lifetime of the transfer
   * operation.
   * @param write_handler Hanled which is called when the transfer completes
   * or an error occurs.
   */

  void async_write(const ConstBufferSequence& cbs, HandlerType&& write_handler);

  /** Return true if the socket is open (i.e. assigned). */
  bool is_open() const;

  /** Return true if the underlying socket is a UNIX domain socket. */
  bool is_unix() const { return socket_.is_unix(); }

  /** Cancel any pending IO operations on socket. Safe to call on a socket
   * which is not open. */
  void cancel() noexcept;

  /** Return address of local endpoint. */
  std::optional<Address> local_address() const noexcept;
  /** Return address of remote endpoint. */
  std::optional<Address> remote_address() const noexcept;

  /** The AsyncStreamSocket must be inherited by the owner and the owner
   * must inherit std::enable_shared_from_this<> and be instantiated as
   * a shared_ptr to ensure that the owners lifetime is always extended
   * over asynchronous IO operations.
   */
  virtual std::shared_ptr<AsyncStreamSocket> get_shared() = 0;

  /** Return pointer to the underlying stream. */
  const ClusterIoStream* stream_ptr() const noexcept { return stream_.get(); }
  /** Return scheme of the underlying stream. */
  const char* scheme() const noexcept {
      if (stream_) return stream_->scheme();
      return "n/a";
  }

  const std::string& log_id() const noexcept { return stream_id_; }
  void print(std::ostream& os) const noexcept;

private:
  /**  */
  void handle_connected(ConnectCompletionHandlerType completion_handler);
  void handle_accepted(ConnectCompletionHandlerType completion_handler);
  /** Start asynchronous read  */
  void do_async_read(Streambuf& buf, CompletionHandlerType completion_handler,
    HandlerType read_handler, size_t total_transferred);
  /** Handle async read operation after the socket has become readable */
  void handle_async_read(Streambuf& buf,
    CompletionHandlerType completion_handler, HandlerType read_handler,
    size_t total_transferred);
  void do_async_write(HandlerType write_handler);
  void handle_async_write(HandlerType write_handler, size_t total_transferred);
  /** Wait for the socket to become ready in direction @p wait, then resume
   * the in-flight write via handle_async_write(). */
  void continue_async_write(VariantSocket::wait_type wait,
    HandlerType write_handler, size_t total_transferred);
  /** Dispatch on the status of a stream write(): complete the handler when the
   * buffer is fully drained, wait for readiness and continue on a short or
   * blocked write, or report eof/error. @p total_transferred is the number of
   * bytes written so far across the whole transfer. When @p defer is true the
   * terminal handler invocation is posted to the io_context instead of being
   * called directly, used on the synchronous first-write path to avoid a
   * reentrant call from within async_write(). */
  void process_write_result(ClusterIoStream::Status status,
    HandlerType write_handler, size_t total_transferred, bool defer);
  /** Invoke @p write_handler with (@p ec, @p bytes_transferred), directly or,
   * when @p defer is true, posted to the io_context. */
  void finish_write(bool defer, error_code ec, size_t bytes_transferred,
    HandlerType write_handler);
  VariantSocket socket_;
  std::unique_ptr<ClusterIoStream> stream_;
  std::string stream_id_;
  bool connect_waited_;
  /** Boolean flag to ensure that only one asynchronous read is
   * active at the time. The check is enabled for debug builds only.
   */
  bool active_read_;
    /** Boolean flag to denote whether a read error has been reported
   * through write handler. Used to detect insufficien error handling
   * from caller. For debug builds only.
   */
  bool read_error_reported_;
  /** Boolean flag to denote whether a write error has been reported
   * through write handler. Used to detect insufficien error handling
   * from caller. For debug builds only.
   */
  bool write_error_reported_;
  ConstBufferSequence write_buffer_;
};

static inline std::ostream& operator<<(
  std::ostream& os, const craft::AsyncStreamSocket& as)
{
  as.print(os);
  return os;
}

} // namespace craft

#endif /* CRAFT_ASYNC_STREAM_SOCKET_HPP */
