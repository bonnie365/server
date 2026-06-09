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

/** @file admin_info.hpp
 *
 * This file contains definition for AdminInfo class. AdminInfo
 * represents the information which Admin needs to provide when
 * registering the session with Leader.
 */


#ifndef CRAFT_ADMIN_INFO_HPP
#define CRAFT_ADMIN_INFO_HPP

#include "craft/clock.hpp"
#include "craft/id.hpp"
#include "craft/incarnation_id.hpp"
#include "craft/state_id.hpp"
#include "craft/types.hpp"

#include "protocol.capnp.h"

#include <set>

namespace craft {

/** @class AdminInfo
 *
 * This class represents the information to submit to the Leader when
 * an Admin session is registered.
 */
class AdminInfo {
public:
  /** Default constructor. */
  AdminInfo()
    : id_()
    , incarnation_()
    , state_id_()
    , session_token_()
    , session_timeout_()
  {
  }

  /** Construct an AdminInfo.
   *
   * @param id An identifier identifying the Admin session.
   * @param incarnation Incarnation number of the Admin session.
   * @param state_id StateId representing the durable state.
   * @param session_token Log index associated to the event which
   *        creates the Admin session. This is provided by the Leader.
   * @param timeout Admin session timeout.
   */
  AdminInfo(const Id& id, IncarnationId incarnation, const StateId& state_id,
    Index session_token, Clock::duration timeout)
    : id_(id)
    , incarnation_(incarnation)
    , state_id_(state_id)
    , session_token_(session_token)
    , session_timeout_(timeout)
  {
    assert(! state_id_.is_nil());
    assert(session_timeout_.count() > 0);
  }

  const Id& id() const { return id_; }
  IncarnationId incarnation() const { return incarnation_; }
  const StateId& state_id() const { return state_id_; }
  Index session_token() const { return session_token_; }
  Clock::duration session_timeout() const { return session_timeout_; }

  bool operator<(const craft::AdminInfo& other) const
  {
    return (id_ < other.id_);
  }

  bool operator==(const craft::AdminInfo& other) const
  {
    return (id_ == other.id_ && incarnation_ == other.incarnation_
      && state_id_ == other.state_id_
      && session_token_ == other.session_token_);
  }

  void write_capnp(craftp::AdminInfo::Builder&) const;
  void read_capnp(craftp::AdminInfo::Reader&);
  void print(std::ostream&) const;

private:
  Id id_;
  IncarnationId incarnation_;
  StateId state_id_;
  Index session_token_;
  Clock::duration session_timeout_;
};
using AdminInfoList = std::set<AdminInfo>;

void write_capnp(const AdminInfoList&,
  ::capnp::List<craftp::AdminInfo, capnp::Kind::STRUCT>::Builder&);
AdminInfoList read_capnp(
  ::capnp::List<craftp::AdminInfo, capnp::Kind::STRUCT>::Reader);


std::ostream& operator<<(std::ostream& os, const craft::AdminInfo& info);
} // namespace craft

#endif // CRAFT_ADMIN_INFO_HPP
