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

#include "craft/clock_source.hpp"
#include "craft/logger.hpp"

#include <boost/algorithm/string.hpp>

/* gmtime_r */
#ifndef __USE_POSIX
#define __USE_POSIX
#endif
#include <time.h>

#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <vector>

static const craft::ClockSource* global_clock_ = nullptr;

void craft::Logger::global_clock(const craft::ClockSource* clock) {
  global_clock_ = clock;
}

namespace {
static std::string timestamp()
{
  std::ostringstream oss;
  std::time_t now;
  if (global_clock_ != nullptr) {
    now = global_clock_->cur_time().time_since_epoch().count();
  } else {
    now = std::chrono::system_clock::now().time_since_epoch().count();
  }
  char str[100];
  std::time_t time = now / 1000000000;
  std::tm tm;
  gmtime_r(&time, &tm);
  std::strftime(str, sizeof(str), "%F %T", &tm);
  oss << str << "." << std::setw(9) << std::setfill('0') << (now % 1000000000);
  return oss.str();
}
} // namespace

craft::Logger::~Logger()
{
  if (cur_level_ >= level_) {
    logger_fn_(cur_level_, os_.str());
  }
}

void craft::Logger::default_logger_fn(int level, const std::string& str)
{
  std::cerr << timestamp() << " "
            << craft::Logger::to_c_string(
                 static_cast<enum craft::Logger::level>(level))
            << ": " << str << std::endl;
}

void craft::Logger::logger_fn(LoggerFn logger_fn)
{
  logger_fn_ = logger_fn;
}

enum craft::Logger::level craft::Logger::from_string(
  const std::string& level_str)
{
  if (level_str == "debug")
    return Logger::debug;
  if (level_str == "info")
    return Logger::info;
  if (level_str == "warn")
    return Logger::warn;
  if (level_str == "error")
    return Logger::error;
  CRAFT_RUNTIME_ERROR("Invalid log level given: '" << level_str << "'");
}

void craft::Logger::config(const std::string& str)
{
  std::vector<std::string> level_filters;
  // Split level and filters
  boost::algorithm::split(level_filters, str, boost::is_any_of(","));
  if (level_filters.empty() == true) {
    CRAFT_RUNTIME_ERROR("Invalid log level configuration'" << str << "'");
  }
  craft::Logger::level(craft::Logger::from_string(level_filters[0]));

  std::lock_guard<std::mutex> lock(filter_mutex_);
  filter_.clear();
  for (size_t i(1); i < level_filters.size(); ++i) {
    filter_.insert(level_filters[i]);
  }
}

craft::LoggerFn craft::Logger::logger_fn_(default_logger_fn);

enum craft::Logger::level craft::Logger::level_(craft::Logger::info);
craft::Logger::filter craft::Logger::filter_;
std::mutex craft::Logger::filter_mutex_;
