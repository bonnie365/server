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

/** @file log_observer.hpp
 *
 * Log observer implementation.
 *
 * The log observer will connect log server via rest api and starts
 * listening notifications about events which have been committed to
 * the log.
 *
 * The log observing happens always throough socket connection. In order
 * to get local notifications about committed events, use state_machine
 * interface instead.
 *
 * For example usage see log_observer_test.cpp
 */

#ifndef CRAFT_LOG_OBSERVER_HPP
#define CRAFT_LOG_OBSERVER_HPP

#include "craft/error_code.hpp"
#include "craft/event.hpp"
#include "craft/io_service.hpp"
#include "craft/types.hpp"

#include <functional>
#include <memory>

namespace craft {
/**
 * Log observer class.
 */
class LogObserver : public std::enable_shared_from_this<LogObserver> {
public:
  /**
   * Construct a log observer.
   *
   * @param io_service Reference to the io service used for
   *                   communication.
   * @param handler Handler function for received events.
   */
  LogObserver(IoService& io_service);
  ~LogObserver();
  /**
   * Connect handler type.
   *
   * @param ec Error code returned by async connect.
   */
  using connect_handler_type = std::function<void(const craft::error_code& ec)>;

  /**
   * Perform asynchronous connect to the log server.
   *
   * @param address Address to connect to.
   * @param connect_handler Handler to be called when the
   *        asynchronous connection operation completes.
   */
  void async_connect(
    const Address& address, connect_handler_type connect_handler);

  /**
   * Event handler type.
   *
   * @param ec Error code.
   * @param event Shared pointer to event which was received from
   *              the log server.
   */
  using event_handler_type = std::function<void(const craft::error_code& ec,
    const std::shared_ptr<const Event>& event)>;

  /**
   * Start async wait for events. The wait does not need to be
   * restarted after each event notification. The @p initial_position
   * is used to determine where to start waiting from.
   *
   * @param initial_position The initial position to start waiting from.
   * @param event_handler Event handler function to be called
   *        on event.
   */
  void async_wait(Index initial_position, event_handler_type event_handler);

  /**
   * @param ec Error code
   * @param message Error message
   */
  using error_handler_type = std::function<void(
    const craft::error_code& ec, const std::string& message)>;

  /**
   * Set error handler.
   *
   * If the handler is non-empty, the handler is called for
   * all encountered errors. If the handler is empty, the observer
   * will throw on error.
   */
  void error_handler(error_handler_type);

  /**
   * Cancel async wait operation.
   */
  void cancel();

  /**
   * Pause event delivery and network reading. When paused, the observer
   * stops reading from the network and does not call the event handler.
   * Events already in the read buffer are preserved.
   */
  void pause();

  /**
   * Resume event delivery and network reading. Any events in the read
   * buffer are delivered via io_service::post to ensure they are not
   * called directly from resume().
   */
  void resume();

  /**
   * Check if the observer is currently paused.
   *
   * @return true if paused, false otherwise.
   */
  bool is_paused() const;

private:
  void handle_header();
  void handle_event();
  void handle_error(const craft::error_code&, const std::string&);
  std::shared_ptr<const Event> read_event();
  void restart_read();
  IoService& io_service_;
  std::shared_ptr<IoService::connection_handle> connection_;
  Streambuf read_buffer_;
  struct EventReader;
  std::unique_ptr<EventReader> event_reader_;
  event_handler_type event_handler_;
  error_handler_type error_handler_;
  bool paused_{false};
};
} // namespace craft

#endif // CRAFT_LOG_OBSERVER_HPP
