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

//
// A sorted, associative container optimized for insertion and removal
// in sort order.
//
// A typical workload emerges when doing pipelined RPC calls over
// network service which provides fifo ordering most of the time
// but may sometimes drop, duplicate or reorder messages:
// * An originator of the RPC call inserts messages into container in
//   strictly monotonically increasing order
// * A RCP call handler receives messages in sequential order
//   most of the time, but may sometimes observe gaps, duplicates
//   or reorderings.
// * An originator of the RPC call will observe responses from the
//   RPC call handler in sequential order most of the time, but may
//   sometimes observe gaps, duplicates or reorderings.
//
// Standard library map is good enough choise for this kind of workload
// if the pipeline stays short, but with long pipelines the insert/erase
// overhead may be tenfold compared to deque. On the other hand
// deque does not provide the convenience of the map.
//
// Seqmap class will provide a sorted, associative container which is
// optimized for the workload described above.
//
// Note that seqmap cannot be used as a drop in replacement for
// std::map as iterators may be invalidated when the container
// is modified.
//

#ifndef CRAFT_SEQMAP_HPP
#define CRAFT_SEQMAP_HPP

#include <algorithm>
#include <deque>

namespace craft {
template <typename Key, typename Value> class Seqmap {
public:
  using value_type = std::pair<Key, Value>;
  using iterator = typename std::deque<value_type>::iterator;
  using const_iterator = typename std::deque<value_type>::const_iterator;
  using reverse_iterator = typename std::deque<value_type>::reverse_iterator;
  using const_reverse_iterator =
    typename std::deque<value_type>::const_reverse_iterator;

  Seqmap()
    : deque_()
  {
  }

  //
  // Insert a new value.
  //
  // Return pair<iterator, bool>, where the first element
  // will contain an iterator pointing to the newly inserted
  // element and the second element contains true if the
  // value was inserted succesfully. If an element matching to
  // the element to be inserted already existed, the boolean
  // will contain failse and the iterator will point to the
  // already existing element.
  //
  // Insertion complexity will be similar to deque O(1) when inserting
  // to either front or back. Complexity of O(Log(N) + N)
  // when inserting to middle.
  //
  std::pair<iterator, bool> insert(const value_type& val)
  {
    std::pair<iterator, bool> ret;
    if (deque_.empty() || deque_.back().first < val.first) {
      deque_.push_back(val);
      ret = std::make_pair(deque_.end() - 1, true);
    } else if (deque_.front().first > val.first) {
      deque_.push_front(val);
      ret = std::make_pair(deque_.begin(), true);
    } else {
      iterator it = std::lower_bound(deque_.begin(), deque_.end(), val, cmp);
      if (it->first != val.first) {
        it = deque_.insert(it, val);
        ret = std::make_pair(it, true);
      } else {
        ret = std::make_pair(it, false);
      }
    }
    return ret;
  }

  size_t erase(const Key& key)
  {
    auto it(find(key));
    if (it != deque_.end()) {
      deque_.erase(it);
      return 1;
    }
    return 0;
  }
  void erase(iterator it) { deque_.erase(it); }

  void erase(iterator begin, iterator end) { deque_.erase(begin, end); }

  void clear() { deque_.clear(); }

  // Pop the first element from the container. The behavior is
  // undefined if called for empty container.
  void pop_front() { deque_.pop_front(); }

  // Return true if the container is empty.
  bool empty() const { return deque_.empty(); }

  // Return the number of stored elements.
  size_t size() const { return deque_.size(); }

  // Iterators
  iterator begin() { return deque_.begin(); }
  iterator end() { return deque_.end(); }
  const_iterator cbegin() const { return deque_.cbegin(); }
  const_iterator cend() const { return deque_.cend(); }

  iterator find(const Key& key)
  {
    // Equal range returns [lower_bound, upper_bound]. If these
    // are the same, the key was not found from the map.
    auto ret(std::equal_range(
      deque_.begin(), deque_.end(), std::make_pair(key, Value()), cmp));
    return (ret.first == ret.second ? deque_.end() : ret.first);
  }

  const_iterator find(const Key& key) const
  {
    // Equal range returns [lower_bound, upper_bound]. If these
    // are the same, the key was not found from the map.
    auto ret(std::equal_range(
      deque_.begin(), deque_.end(), std::make_pair(key, Value()), cmp));
    return (ret.first == ret.second ? deque_.end() : ret.first);
  }

  iterator lower_bound(const Key& key)
  {
    return std::lower_bound(
      deque_.begin(), deque_.end(), std::make_pair(key, Value()), cmp);
  }

private:
  static bool cmp(const value_type& left, const value_type& right)
  {
    return (left.first < right.first);
  }
  std::deque<value_type> deque_;
};
} // namespace craft

#endif // CRAFT_SEQMAP_HPP
