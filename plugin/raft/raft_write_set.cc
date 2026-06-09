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

#include "raft_write_set.h"

#include "my_global.h"
#include "my_dbug.h"

#include "mysql/plugin_raft_replication.h"

#include "mraft_protocol.capnp.h"
#include "mraft/capnp_helpers.hpp"

#include "craft/buffer.hpp"
#include "craft/capnp_helpers.hpp"
#include "craft/const_buffer.hpp"
#include "craft/exception.hpp"
#include "craft/logger.hpp"

#include <capnp/serialize-packed.h>
#include <kj/exception.h>
#include <ostream>

namespace
{

void write_keys(mraftp::KeySetNode::Builder &key_builder,
                const rrp_key_set_node_t &key_from)
{
  // Use depth-first traversal as the nesting level is less than the
  // capnp's limit.

  key_builder.setPath(kj::ArrayPtr<const kj::byte>(
      static_cast<const kj::byte *>(key_from.path.data), key_from.path.size));
  key_builder.setType(static_cast<mraftp::KeySetNode::Type>(key_from.type));
  auto nodes_builder= key_builder.initNodes(key_from.nodes_size);

  for (int64_t i= 0; i < key_from.nodes_size; ++i)
  {
    auto node_builder= nodes_builder[i];
    write_keys(node_builder, key_from.nodes[i]);
  }
}

mraftp::WriteSet::Kind rrp_to_mraftp_kind(rrp_ws_kind_t rrp_kind)
{
  switch (rrp_kind)
  {
    case RRP_KIND_TOI:
      return mraftp::WriteSet::Kind::TOI;
    case RRP_KIND_NBO_BEGIN:
      DBUG_ASSERT(0); /* NBO_BEGIN should use nboBegin union variant */
      return mraftp::WriteSet::Kind::TOI;
    case RRP_KIND_NBO_END:
      DBUG_ASSERT(0); /* NBO_END should use nboEnd union variant */
      return mraftp::WriteSet::Kind::TOI;
    case RRP_KIND_TRX_ATOMIC:
      return mraftp::WriteSet::Kind::TRX_ATOMIC;
    case RRP_KIND_TRX_START:
      return mraftp::WriteSet::Kind::TRX_START;
    case RRP_KIND_TRX_FRAGMENT:
      return mraftp::WriteSet::Kind::TRX_FRAGMENT;
    case RRP_KIND_TRX_COMMIT:
      return mraftp::WriteSet::Kind::TRX_COMMIT;
    case RRP_KIND_TRX_ROLLBACK:
      return mraftp::WriteSet::Kind::TRX_ROLLBACK;
    case RRP_KIND_XA_PREPARE:
      return mraftp::WriteSet::Kind::XA_PREPARE;
    case RRP_KIND_XA_COMMIT:
      DBUG_ASSERT(0); /* XA_COMMIT should use xaCommit union variant */
      return mraftp::WriteSet::Kind::TOI;
    case RRP_KIND_XA_ROLLBACK:
      DBUG_ASSERT(0); /* XA_ROLLBACK should use xaRollback union variant */
      return mraftp::WriteSet::Kind::TOI;
    default:
      // Handle unknown or NONE case
      return mraftp::WriteSet::Kind::TOI; // Default fallback
  }
}

rrp_ws_kind_t mraftp_to_rrp_kind(mraftp::WriteSet::Kind mraftp_kind)
{
  switch (mraftp_kind)
  {
    case mraftp::WriteSet::Kind::TOI:
      return RRP_KIND_TOI;
    case mraftp::WriteSet::Kind::TRX_ATOMIC:
      return RRP_KIND_TRX_ATOMIC;
    case mraftp::WriteSet::Kind::TRX_START:
      return RRP_KIND_TRX_START;
    case mraftp::WriteSet::Kind::TRX_FRAGMENT:
      return RRP_KIND_TRX_FRAGMENT;
    case mraftp::WriteSet::Kind::TRX_COMMIT:
      return RRP_KIND_TRX_COMMIT;
    case mraftp::WriteSet::Kind::TRX_ROLLBACK:
      return RRP_KIND_TRX_ROLLBACK;
    case mraftp::WriteSet::Kind::XA_PREPARE:
      return RRP_KIND_XA_PREPARE;
    default:
      // Handle unknown case
      return RRP_KIND_NONE; // Default fallback
  }
}


} // namespace

static craft::Buffer build_write_set_buffer(const rrp_write_set_t *write_set,
                                     mraft::Seqno last_committed)
{
  DBUG_ASSERT(write_set->kind != RRP_KIND_NBO_BEGIN);
  DBUG_ASSERT(write_set->kind != RRP_KIND_NBO_END);
  craft::Buffer ret;
  craft::BufferOutputStream os{ret};
  mraft::write_helper<mraftp::ReadOrWriteSet>(
      os, [write_set, last_committed](auto root) {
    auto builder= root.initWrite();
    builder.setKind(
        rrp_to_mraftp_kind(static_cast<rrp_ws_kind_t>(write_set->kind)));
    builder.setPaPolicy(
        static_cast<mraftp::WriteSet::PaPolicy>(write_set->pa_policy));
    builder.setClientId(write_set->client_id);
    builder.setTransactionId(write_set->transaction_id);
    /* At the moment read view low and read view are the same. */
    builder.setReadViewLow(write_set->read_view);
    builder.setReadViewOffset(0);
    builder.setLastCommittedOffset(last_committed.get() - write_set->read_view);
    builder.setData(kj::ArrayPtr<const kj::byte>(
        static_cast<const kj::byte *>(write_set->data.data),
        write_set->data.size));

    auto key_builder= builder.initKeys();
    write_keys(key_builder, write_set->keys);
  });
  return ret;
}

static craft::Buffer build_nbo_begin_buffer(const rrp_write_set_t *write_set)
{
  DBUG_ASSERT(write_set->kind == RRP_KIND_NBO_BEGIN);
  craft::Buffer ret;
  craft::BufferOutputStream os{ret};
  mraft::write_helper<mraftp::ReadOrWriteSet>(
      os, [write_set](auto root) {
    auto builder= root.initNboBegin();
    builder.setData(kj::ArrayPtr<const kj::byte>(
        static_cast<const kj::byte *>(write_set->data.data),
        write_set->data.size));
    auto key_builder= builder.initKeys();
    write_keys(key_builder, write_set->keys);
  });
  return ret;
}

static craft::Buffer build_nbo_end_buffer(const Nbo_begin_meta *nbo_begin_meta)
{
  craft::Buffer ret;
  craft::BufferOutputStream os{ret};
  mraft::write_helper<mraftp::ReadOrWriteSet>(
      os, [nbo_begin_meta](auto root) {
    auto builder= root.initNboEnd();
    builder.setBeginClientId(
        craft::id_reader({nbo_begin_meta->client_id.data,
                          nbo_begin_meta->client_id.size}));
    builder.setBeginRpcId(nbo_begin_meta->rpc_seqno);
    builder.setBeginIncarnation(nbo_begin_meta->incarnation);
    builder.setBeginSeqno(nbo_begin_meta->seqno);
  });
  return ret;
}

static craft::Buffer build_xa_commit_buffer(const rrp_write_set_t *write_set,
                                             mraft::Seqno last_committed)
{
  DBUG_ASSERT(write_set->kind == RRP_KIND_XA_COMMIT);
  craft::Buffer ret;
  craft::BufferOutputStream os{ret};
  mraft::write_helper<mraftp::ReadOrWriteSet>(
      os, [write_set, last_committed](auto root) {
    auto builder= root.initXaCommit();
    builder.setTransactionId(write_set->transaction_id);
    if (write_set->xa_node_id.size > 0)
    {
      builder.setXaOriginNodeId(craft::id_reader({write_set->xa_node_id.data,
                                            write_set->xa_node_id.size}));
    }
    builder.setLastCommitted(last_committed.get());
  });
  return ret;
}

static craft::Buffer build_xa_rollback_buffer(const rrp_write_set_t *write_set,
                                                mraft::Seqno last_committed)
{
  DBUG_ASSERT(write_set->kind == RRP_KIND_XA_ROLLBACK);
  craft::Buffer ret;
  craft::BufferOutputStream os{ret};
  mraft::write_helper<mraftp::ReadOrWriteSet>(
      os, [write_set, last_committed](auto root) {
    auto builder= root.initXaRollback();
    builder.setTransactionId(write_set->transaction_id);
    if (write_set->xa_node_id.size > 0)
    {
      builder.setXaOriginNodeId(craft::id_reader({write_set->xa_node_id.data,
                                            write_set->xa_node_id.size}));
    }
    builder.setLastCommitted(last_committed.get());
  });
  return ret;
}

craft::Buffer build_read_or_write_set_buffer(const rrp_write_set_t *write_set,
                                             mraft::Seqno last_committed,
                                             const Nbo_begin_meta *nbo_begin_meta)
{
  DBUG_ASSERT(write_set);
  /* nbo_begin_meta should be submitted only for NBO_END */
  DBUG_ASSERT(!nbo_begin_meta || write_set->kind == RRP_KIND_NBO_END);
  switch (write_set->kind)
  {
    case RRP_KIND_NBO_BEGIN:
      return build_nbo_begin_buffer(write_set);
    case RRP_KIND_NBO_END:
      return build_nbo_end_buffer(nbo_begin_meta);
    case RRP_KIND_XA_COMMIT:
      return build_xa_commit_buffer(write_set, last_committed);
    case RRP_KIND_XA_ROLLBACK:
      return build_xa_rollback_buffer(write_set, last_committed);
    default:
      return build_write_set_buffer(write_set, last_committed);
  }
}

void read_write_set(const mraftp::WriteSet::Reader& reader,
                    rrp_write_set_t *write_set)
{
  write_set->kind= mraftp_to_rrp_kind(reader.getKind());
  write_set->pa_policy= static_cast<rrp_ws_pa_policy_t>(reader.getPaPolicy());
  write_set->client_id= reader.getClientId();
  write_set->transaction_id= reader.getTransactionId();
  write_set->read_view= reader.getReadViewLow() + reader.getReadViewOffset();
  write_set->last_committed=
      reader.getReadViewLow() + reader.getLastCommittedOffset();
  if (reader.hasData())
  {
    write_set->data.data= reader.getData().begin();
    write_set->data.size= reader.getData().size();
  }
  else
  {
    write_set->data.data= nullptr;
    write_set->data.size= 0;
  }
  write_set->xa_node_id= {{0,}, 0};
  /* nbo_begin_seqno is looked up in handle_nbo_end by matching NBO END
     metadata against stored NBO entries in m_nbo_map */
  write_set->nbo_begin_seqno= 0;
}

craft::Buffer build_error_vote_buffer(const rrp_apply_error_t *apply_error)
{
  craft::Buffer ret;
  craft::BufferOutputStream os{ret};
  DBUG_ASSERT(apply_error->position > 0);
  DBUG_ASSERT(apply_error->seqno > 0);
  mraft::write_helper<mraftp::ReadOrWriteSet>(os, [apply_error](auto root) {
    auto builder= root.initVote();
    builder.setData(kj::ArrayPtr<const kj::byte>(
        static_cast<const kj::byte *>(apply_error->data.data),
        apply_error->data.size));
    const void *const id_data(&apply_error->sender_id.data[0]);
    builder.setSenderId(kj::ArrayPtr<const kj::byte>(
        static_cast<const kj::byte *>(id_data), apply_error->sender_id.size));
    builder.setSeqno(apply_error->seqno);
    builder.setPosition(apply_error->position);
  });
  return ret;
}

void read_error_vote(const mraftp::ErrorVote::Reader& reader,
                     rrp_apply_error_t *apply_error)
{
  if (reader.hasData())
  {
    apply_error->data.data= reader.getData().begin();
    apply_error->data.size= reader.getData().size();
  }
  else
  {
    apply_error->data.data= nullptr;
    apply_error->data.size= 0;
  }
  if (reader.hasSenderId())
  {
    apply_error->sender_id= raft_make_rrp_id(craft::read_id(reader.getSenderId()));
  }
  else
  {
    apply_error->sender_id= {{0,}, 0};
  }
  apply_error->seqno= reader.getSeqno();
  apply_error->position= reader.getPosition();
}

rrp_id_t raft_make_rrp_id(const craft::Id &id)
{
  /*
    Both buffer sizes are fixed at compile time: a craft::Id holds at most
    craft::Id::max_size bytes (data_size() scans exactly that buffer and never
    reports more), and rrp_id_t::data is a fixed array. The static_assert below
    guarantees the destination can hold any craft::Id, so the memcpy can never
    overflow and no runtime length check is needed here. Oversized wire data is
    rejected upstream, when the craft::Id is constructed from the capnp buffer.
    ret is value-initialized so any bytes past ret.size are deterministically
    zero.
  */
  static_assert(craft::Id::max_size <= sizeof(rrp_id_t::data),
                "rrp_id_t::data must be able to hold any craft::Id");
  rrp_id_t ret{};
  ::memcpy(ret.data, id.data(), id.data_size());
  ret.size= id.data_size();
  return ret;
}

void read_xa_commit(const mraftp::XaData::Reader& reader,
                    rrp_write_set_t *write_set)
{
  ::memset(write_set, 0, sizeof(*write_set));
  write_set->kind= RRP_KIND_XA_COMMIT;
  write_set->transaction_id= reader.getTransactionId();
  if (reader.hasXaOriginNodeId())
    write_set->xa_node_id=
      raft_make_rrp_id(craft::read_id(reader.getXaOriginNodeId()));
  write_set->last_committed= reader.getLastCommitted();
}

void read_xa_rollback(const mraftp::XaData::Reader& reader,
                      rrp_write_set_t *write_set)
{
  ::memset(write_set, 0, sizeof(*write_set));
  write_set->kind= RRP_KIND_XA_ROLLBACK;
  write_set->transaction_id= reader.getTransactionId();
  if (reader.hasXaOriginNodeId())
    write_set->xa_node_id=
      raft_make_rrp_id(craft::read_id(reader.getXaOriginNodeId()));
  write_set->last_committed= reader.getLastCommitted();
}

std::ostream &operator<<(std::ostream &os, const rrp_apply_error_t& ae)
{
  os << "{ '";
  if (ae.data.size > 0)
  {
    os.write(static_cast<const char*>(ae.data.data),
             static_cast<std::streamsize>(ae.data.size));
  }
  os << "'[" << ae.data.size << "], seqno: " << ae.seqno
     << ", pos: " << ae.position
     << ", sender: " << craft::Id(ae.sender_id.data, ae.sender_id.size)
     << " }";
  DBUG_ASSERT(sizeof(ae.sender_id.data) >= ae.sender_id.size);
  return os;
}
