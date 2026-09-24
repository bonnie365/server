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

#ifndef CRAFT_RPC_VISITOR_HPP
#define CRAFT_RPC_VISITOR_HPP

#include "craft/exception.hpp"
#include <memory>

namespace craft {
// Forward declarations
class AppendEntriesCall;
class AppendEntriesResult;
class RequestVoteCall;
class RequestVoteResult;
class PreVoteCall;
class PreVoteResult;
class RegisterAdminCall;
class RegisterAdminResult;
class DeregisterAdminCall;
class DeregisterAdminResult;
class AdminCommandCall;
class AdminCommandResult;
class RegisterClientCall;
class RegisterClientResult;
class DeregisterClientCall;
class DeregisterClientResult;
class ClientRequestCall;
class ClientRequestResult;
class ClientConfigCall;
class ClientConfigResult;
class ClientFeedbackCall;
class LeaderRequestCall;
class LeaderRequestResult;

static inline void not_implemented()
{
  throw NotImplementedError();
}

class RpcVisitor {
public:
  virtual ~RpcVisitor() = default;
  virtual void visit(const std::shared_ptr<const AppendEntriesCall>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const AppendEntriesResult>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const RequestVoteCall>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const RequestVoteResult>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const PreVoteCall>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const PreVoteResult>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const RegisterAdminCall>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const RegisterAdminResult>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const DeregisterAdminCall>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const DeregisterAdminResult>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const AdminCommandCall>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const AdminCommandResult>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const RegisterClientCall>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const RegisterClientResult>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const DeregisterClientCall>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const DeregisterClientResult>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const ClientRequestCall>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const ClientRequestResult>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const ClientConfigCall>&) {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const ClientConfigResult>&) {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const ClientFeedbackCall>&) {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const LeaderRequestCall>&)
  {
    not_implemented();
  }
  virtual void visit(const std::shared_ptr<const LeaderRequestResult>&)
  {
    not_implemented();
  }
};
} // namespace craft

#endif // CRAFT_RPC_VISITOR_HPP
