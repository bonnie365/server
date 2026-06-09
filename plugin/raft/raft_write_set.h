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

#ifndef RAFT_WRITE_SET_H
#define RAFT_WRITE_SET_H

#include "mysql/plugin_raft_replication.h"
#include "craft/buffer.hpp"
#include "mraft/seqno.hpp"
#include "mraft_protocol.capnp.h"

#include <ostream>

namespace craft { class Id; }

/*
  Convert a craft::Id into a fixed-size rrp_id_t.

  This is the single conversion used by every site that turns a craft::Id read
  off the wire into a rrp_id_t (write-set deserialization, certification
  metadata, cluster views, sender ids, ...). Both widths are fixed at compile
  time (craft::Id::max_size and sizeof(rrp_id_t::data)); their relationship is
  enforced by a static_assert in the implementation so the copy can never
  overflow the destination. Oversized wire data is rejected earlier, when the
  craft::Id itself is constructed.
*/
rrp_id_t raft_make_rrp_id(const craft::Id &id);

/* NBO BEGIN metadata for NBO_END write sets */
struct Nbo_begin_meta {
  rrp_id_t client_id;
  int64_t rpc_seqno;
  unsigned long long incarnation;
  int64_t seqno;  /* Certification seqno from NBO_BEGIN (map key) */
};

/*
  Serialize write_set into buffer. The resulting write set is
  wrapped in mraft::ReadOrWriteSet Capnp union.
 */
craft::Buffer build_read_or_write_set_buffer(const rrp_write_set_t *write_set,
                                             mraft::Seqno last_committed,
                                             const Nbo_begin_meta *nbo_begin_meta);

/*

 */
void read_write_set(const mraftp::WriteSet::Reader& reader,
                    rrp_write_set_t *write_set);

/*
  Serialize apply error into vote Buffer. The result is
  wrapped in mraft::ReadOrWriteSet Capnp union.
 */
craft::Buffer build_error_vote_buffer(const rrp_apply_error_t *apply_error);

/*
  Read error vote from the buffer
 */
void read_error_vote(const mraftp::ErrorVote::Reader& reader,
                     rrp_apply_error_t *apply_error);

/*
  Read XA commit from the buffer
 */
void read_xa_commit(const mraftp::XaData::Reader& reader,
                    rrp_write_set_t *write_set);

/*
  Read XA rollback from the buffer
 */
void read_xa_rollback(const mraftp::XaData::Reader& reader,
                      rrp_write_set_t *write_set);

std::ostream &operator<<(std::ostream &os, const rrp_apply_error_t& ae);

#endif /* RAFT_WRITE_SET_H */
