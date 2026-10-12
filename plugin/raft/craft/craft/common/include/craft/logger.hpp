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

/** @file logger.hpp
 *
 * Logging facility.
 *
 * Example usage:
 *
 * log_error() << "Error message";
 *
 * Debug logging with filtering:
 *
 * LOG_DEBUG_F("filter") << "Debug message";
 *
 * outputs the message only if "filter" has been configured via
 * craft::Logger::config.
 */

#pragma once
#ifndef CRAFT_LOGGER_HPP
#define CRAFT_LOGGER_HPP

#include "craft/exception.hpp"

#include <cassert>
#include <mutex>
#include <sstream>
#include <unordered_set>

namespace craft {
class ClockSource;
/** Logger callback type for user defined logging functions. */
typedef void (*LoggerFn)(int level, const std::string&);

/** @class logger
 *
 * Logging facility implementation.
 */
class Logger {
public:
  /** Log level enumeration */
  enum level {
    /** Debug level log messages. */
    debug,
    /** Informational level messages. */
    info,
    /** Warning level log messages. */
    warn,
    /** Error level log messages. */
    error
  };

  /** Log filter type. */
  using filter = std::unordered_set<std::string>;

  Logger() = delete;

  /**
   * Construct a Logger object.
   *
   * @param level Desired logging level for a log message.
   * @param prefix Optional prefix for log message.
   *
   */
  Logger(enum level level, const char* prefix = nullptr)
    : cur_level_(level)
    , os_()
  {
    if (prefix)
      os_ << prefix << ": ";
  }

  // Non-copy-constructible
  Logger(const Logger&) = delete;
  // Non-copyable
  Logger& operator=(const Logger&) = delete;

  /**
   * Destructs log object and writes constructed log message
   * through configured logging function.
   */
  virtual ~Logger();

  /** Get ostream instance associated with log object. */
  std::ostream& get() { return os_; }

  /** Ostream operator. */
  template <typename T> std::ostream& operator<<(const T& val)
  {
    return (os_ << val);
  }

  /** Set logging function */
  static void logger_fn(LoggerFn logger_fn);

  /** Get the currently configured logging function. */
  static LoggerFn logger_fn() { return logger_fn_; }

  /** Get logging level. */
  static enum level level() { return level_; }

  /**
   * Configure Logger from config string. The format is
   *
   * <level>[,filter1[,filter2]...]
   *
   * where the level is one of trace,debug,info,warn,error
   * and filters are debug logging level filters. Debug logging
   * level filter 'all' is reserved and turns on all debug messages.
   *
   */
  static void config(const std::string& str);

  /**
   * Check if the configured logging filter has match for
   * str argument. If the filter contains "all", every string
   * will provide a match.
   *
   * @param str String to look match for.
   *
   * @return True if match was found, false otherwise.
   */
  static bool filter_match(const char* str)
  {
    std::lock_guard<std::mutex> lock(filter_mutex_);
    return (filter_.count(str) || filter_.count("all"));
  }

  /** Set global clock source. */
  static void global_clock(const craft::ClockSource* clock);

  static const char* to_c_string(enum Logger::level level)
  {
    switch (level) {
    case Logger::debug:
      return "debug";
    case Logger::info:
      return "info";
    case Logger::warn:
      return "warn";
    case Logger::error:
      return "error";
    }
    return "unknown";
  }

  static enum level from_string(const std::string& level_str);

private:
  // Set logging level
  static void level(enum Logger::level level)
  {
    level_ = level;
  }

  enum level cur_level_;
  static enum level level_;
  static craft::Logger::filter filter_;
  static std::mutex filter_mutex_;
  static LoggerFn logger_fn_;
  static void default_logger_fn(int level, const std::string& str);
  std::ostringstream os_;
};

/** @class log_error
 *
 * Helper class to log messages with error log level.
 */
class log_error : public Logger {
public:
  log_error(const char* prefix = nullptr)
    : Logger(Logger::error, prefix)
  {
  }
};

/** @class log_warning
 *
 * Helper class to log messages with warning log level.
 */
class log_warning : public Logger {
public:
  log_warning(const char* prefix = nullptr)
    : Logger(Logger::warn, prefix)
  {
  }
};

using log_warn = log_warning;

/** @class log_info
 *
 * Helper class to log messages with info log level.
 */
class log_info : public Logger {
public:
  log_info(const char* prefix = nullptr)
    : Logger(Logger::info, prefix)
  {
  }
};

/** @class log_debug
 *
 * Helper class to log messages with debug log level.
 */
class log_debug : public Logger {
public:
  log_debug(const char* prefix = nullptr)
    : Logger(Logger::debug, prefix)
  {
  }
};
} // namespace craft

/**
 * Helper macro for debug logging. The log_debug object is constructed
 * only if the current logging level is debug and the given _filter
 * argument has a match in configured log filter.
 */
#define LOG_DEBUG_F(_filter)                                                   \
  if (craft::Logger::level() > craft::Logger::debug) {                         \
  } else if (! craft::Logger::filter_match(_filter)) {                       \
  } else                                                                       \
    craft::log_debug(_filter)

#define NLOG_DEBUG_F(_name, _filter) LOG_DEBUG_F(_filter) << _name << ": "
#endif // CRAFT_LOGGER_HPP
