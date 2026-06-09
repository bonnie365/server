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

#pragma once
#ifndef CRAFT_EXCEPTION_HPP
#define CRAFT_EXCEPTION_HPP

#include "backtrace.hpp"

#include <cassert>
#include <stdexcept>

namespace craft {

extern bool exception_tracing;
extern bool abort_on_exception;
void log_exception_trace();

class BasicException : public std::exception {
public:
  BasicException()
    : backtrace_()
  {
    if (exception_tracing == true) {
      backtrace_ = craft::backtrace();
    }
    if (abort_on_exception == true) {
      ::abort();
    }
  }

  ~BasicException()
  {
    if (exception_tracing == true) {
      log_exception_trace();
    }
  }
  const std::string backtrace() const { return backtrace_; }

private:
  std::string backtrace_;
};

class RuntimeError : public std::runtime_error {
public:
  RuntimeError(const std::string& str)
    : std::runtime_error(str)
  {
    if (exception_tracing == true) {
      log_exception_trace();
    }
    if (abort_on_exception == true) {
      ::abort();
    }
  }
  ~RuntimeError()
  {
    if (exception_tracing == true) {
      log_exception_trace();
    }
  }
};

class LengthError : public std::length_error {
public:
  LengthError(const std::string& str)
    : std::length_error(str)
  {
    if (exception_tracing == true) {
      log_exception_trace();
    }
    if (abort_on_exception) {
      ::abort();
    }
  }
  ~LengthError()
  {
    if (exception_tracing == true) {
      log_exception_trace();
    }
  }
};

class InvalidArgument : public std::invalid_argument {
public:
  InvalidArgument(const std::string& str)
    : std::invalid_argument(str)
  {
    if (exception_tracing == true) {
      log_exception_trace();
    }
  }
  ~InvalidArgument()
  {
    if (exception_tracing == true) {
      log_exception_trace();
    }
  }
};

class NotImplementedError : public craft::RuntimeError {
public:
  NotImplementedError()
    : craft::RuntimeError("not implemented")
  {
    log_exception_trace();
  }
};

class OpenFileError : public std::runtime_error {
public:
  OpenFileError(const std::string& str)
    : std::runtime_error(str)
  {
    if (exception_tracing == true) {
      log_exception_trace();
    }
  }
  ~OpenFileError()
  {
    if (exception_tracing == true) {
      log_exception_trace();
    }
  }
};

class FileNotFound : public craft::BasicException {
};

class AlreadyExistsError : public craft::BasicException {
};

class DoesNotExistError : public craft::BasicException {
};

class NotConnectedError : public craft::RuntimeError {
  public:
  NotConnectedError() : RuntimeError("not connected") { }
};

class NoBufferSpaceError : public craft::BasicException {
};
} // namespace craft

#define CRAFT_THROW_ERROR(_exc, _msg)                                          \
  do {                                                                         \
    std::ostringstream oss;                                                    \
    oss << _msg;                                                               \
    throw _exc(oss.str());                                                     \
  } while (0)

/**
 * Throw RuntimeError with message.
 */
#define CRAFT_RUNTIME_ERROR(_msg)                                              \
  do {                                                                         \
    std::ostringstream oss;                                                    \
    oss << _msg;                                                               \
    throw craft::RuntimeError(oss.str());                                      \
  } while (0)

#endif // CRAFT_EXCEPTION_HPP
