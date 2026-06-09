/*
 * Copyright (C) 2026 MariaDB plc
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

#ifndef CRAFT_SEGMENT_ID_HPP
#define CRAFT_SEGMENT_ID_HPP

#include "id.hpp"

#include <cstddef>
#include <functional>
#include <iosfwd>
#include <string>

namespace craft {

/**
 * Strong type wrapper for a datacenter segment identifier. Distinct
 * from craft::Id so that mix-ups between node ids and segment ids are
 * caught at compile time (e.g. indexing a map<SegmentId, ...> with an
 * Id that names a node).
 */
class SegmentId {
public:
  SegmentId() = default;
  explicit SegmentId(const std::string& s) : id_(s) {}
  explicit SegmentId(const void* ptr, size_t size) : id_(ptr, size) {}
  explicit SegmentId(const Id& id) : id_(id) {}

  bool is_nil() const { return id_.is_nil(); }

  static const SegmentId& nil()
  {
    static const SegmentId nil_{};
    return nil_;
  }

  std::string to_string() const { return id_.to_string(); }

  bool operator==(const SegmentId& o) const { return id_ == o.id_; }
  bool operator!=(const SegmentId& o) const { return id_ != o.id_; }
  bool operator<(const SegmentId& o) const { return id_ < o.id_; }

  std::size_t hash() const noexcept { return id_.hash(); }

  /** Return the underlying Id. Used by capnp serialization helpers
   *  which operate on craft::Id data; callers should treat this as an
   *  opaque byte blob, not as a node identifier. */
  const Id& as_id() const { return id_; }

private:
  Id id_;
};

std::ostream& operator<<(std::ostream& os, const SegmentId& sid);

} // namespace craft

namespace std {
template <>
struct hash<craft::SegmentId> {
  std::size_t operator()(const craft::SegmentId& sid) const noexcept
  {
    return sid.hash();
  }
};
} // namespace std

#endif // CRAFT_SEGMENT_ID_HPP
