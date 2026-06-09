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

#ifndef MRAFT_REPLICATION_CERT_META_H
#define MRAFT_REPLICATION_CERT_META_H

#include "mraft_protocol.capnp.h"

#include <cstddef>
#include <iosfwd>
#include <string>
#include <vector>

namespace craft
{
class Buffer;
class ConstBuffer;
} // namespace craft

namespace mraft
{
/**
 * Outcome of CertMeta::read / VoteResult::read.
 *
 * The on-wire CertResult is a discriminated union with a forward-
 * compat 'unknown' arm; an older binary reading a newer wire format
 * may legitimately see that arm and must not treat it as corruption.
 * Callers use this enum to distinguish:
 *
 *   - ok: parsed the expected arm; the destination object is populated.
 *   - unknown_arm: peer wrote CertResult.unknown (forward-compat
 *     passthrough); the destination object is unchanged. Callers
 *     should ignore (matches the deliver_request UNKNOWN convention)
 *     and must not assert.
 *   - error: hard failure -- wrong arm (e.g. CertMeta reader fed a
 *     VOTE buffer), malformed buffer, or parser exception. The
 *     destination object is left unchanged. Callers should treat
 *     this as a bug or wire corruption and may assert in debug.
 */
enum class ReadStatus
{
  ok,
  unknown_arm,
  error,
};

struct CertMeta
{
  /** Total order sequence number. */
  long long seqno{0};
  /** Total order sequnce number this write set depends on. */
  long long depends_on{0};
  /** Optional annotation. */
  std::string annotation{};
  /** Victim key path in case of conflict. */
  std::string victim_key_path{};
  /** Granted key path in case of conflict. */
  std::string granted_key_path{};

  /** Write cert meta into buf. */
  void write(craft::Buffer &buf) const;

  /**
   * Read cert meta from buf. Non-throwing: parser failures are
   * converted to ReadStatus::error.
   *
   * @return See ReadStatus. On anything other than ok the destination
   *         object is left unchanged.
   */
  ReadStatus read(const craft::ConstBuffer &buf);

  void print(std::ostream& os) const;
};

struct VoteResult
{
  /** Error voting verdict */
  mraftp::VoteResult vote_result{};
  /** Winning vote string */
  std::vector<std::byte> winning_vote{};
  /** Maximum log position processed by all nodes */
  long long commit_cut{0};

  /** Write vote result into buf. */
  void write(craft::Buffer &buf) const;

  /**
   * Read vote result from buf. Non-throwing: parser failures are
   * converted to ReadStatus::error.
   *
   * @return See ReadStatus. On anything other than ok the destination
   *         object is left unchanged.
   */
  ReadStatus read(const craft::ConstBuffer &buf);

  void print(std::ostream& os) const;
};

// Helper function to print std::vector<std::byte> printable
// representation
std::ostream& print_byte_vector(
  std::ostream& os, const std::vector<std::byte>& data);

/**
 * Convert winning vote to string.
 *
 * @return String representation of winning vote.
 */
std::string vote_to_string(const std::vector<std::byte>& data);
} // namespace mraft

std::ostream &operator<<(std::ostream &os, mraftp::VoteResult res);

#endif /* MRAFT_REPLICATION_CERT_META_H */
