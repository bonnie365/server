/* Copyright 2022 Codership Oy <http://www.codership.com>

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA */

/*
  Logging functions for Raft units.
 */

#ifndef RAFT_LOGGER_H
#define RAFT_LOGGER_H

#include "craft/logger.hpp"

namespace raft
{
static const char *log_prefix= nullptr;
struct log_error : public craft::log_error
{
  log_error() : craft::log_error(log_prefix) {}
};
struct log_warn : public craft::log_warning
{
  log_warn() : craft::log_warning(log_prefix) {}
};

struct log_info : public craft::log_info
{
  log_info() : craft::log_info(log_prefix) {}
};

struct log_debug : public craft::log_debug
{
  log_debug() : craft::log_debug(log_prefix) {}
};

/* Use filtered debug log macro from Craft. */
#define RAFT_LOG_DEBUG_F LOG_DEBUG_F

} // namespace raft

#endif /* RAFT_LOGGER_H */
