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

/** @file latency_tracker.hpp
 *
 * Latency tracking with sub-decade linear histogram and rolling window.
 *
 * Uses a histogram with variable resolution per decade to capture latency
 * distribution across several orders of magnitude (microseconds to seconds).
 * A 60-second rolling window with multiple slots ensures transient spikes
 * fade out while remaining detectable with sub-minute sampling.
 *
 * Histogram bucket layout (sub-decade linear):
 *   Range              Resolution   Buckets   Cumulative
 *   0 us - 100 us      100 us       1         1
 *   100 us - 1000 us   10 us        90        91
 *   1 ms - 10 ms       100 us       90        181
 *   10 ms - 100 ms     1 ms         90        271
 *   100 ms - 1000 ms   10 ms        90        361
 *   > 1000 ms          overflow     1         362
 */

#ifndef CRAFT_LATENCY_TRACKER_HPP
#define CRAFT_LATENCY_TRACKER_HPP

#include "craft/clock.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace craft {

/** @class LatencyHistogram
 * Sub-decade linear histogram for latency measurements.
 * Provides O(1) bucket lookup and percentile computation. */
class LatencyHistogram {
public:
  using Duration = Clock::duration;

  // Histogram structure constants
  static constexpr size_t num_buckets = 362;

  // Decade boundaries in microseconds
  static constexpr int64_t decade_0_end = 100;     // 0-100us: 1 bucket
  static constexpr int64_t decade_1_end = 1000;    // 100us-1ms: 90 buckets
  static constexpr int64_t decade_2_end = 10000;   // 1ms-10ms: 90 buckets
  static constexpr int64_t decade_3_end = 100000;  // 10ms-100ms: 90 buckets
  static constexpr int64_t decade_4_end = 1000000; // 100ms-1s: 90 buckets

  // Resolution per decade in microseconds
  static constexpr int64_t decade_0_res = 100;
  static constexpr int64_t decade_1_res = 10;
  static constexpr int64_t decade_2_res = 100;
  static constexpr int64_t decade_3_res = 1000;
  static constexpr int64_t decade_4_res = 10000;

  // Bucket index offsets
  static constexpr size_t decade_1_offset = 1;
  static constexpr size_t decade_2_offset = 91;
  static constexpr size_t decade_3_offset = 181;
  static constexpr size_t decade_4_offset = 271;
  static constexpr size_t overflow_bucket = 361;

  LatencyHistogram() { buckets_.fill({}); }

  /** Record a latency sample into the appropriate bucket. */
  void record(Duration latency)
  {
    auto us
      = std::chrono::duration_cast<std::chrono::microseconds>(latency).count();
    if (us < 0)
      us = 0;

    size_t bucket = bucket_index(us);
    ++buckets_[bucket].count;
    buckets_[bucket].sum += us;
    ++count_;
    total_sum_ += us;

    if (us > max_us_) {
      max_us_ = us;
    }
  }

  /** Merge another histogram into this one. */
  void merge(const LatencyHistogram& other)
  {
    for (size_t i = 0; i < num_buckets; ++i) {
      buckets_[i].count += other.buckets_[i].count;
      buckets_[i].sum += other.buckets_[i].sum;
    }
    count_ += other.count_;
    total_sum_ += other.total_sum_;
    if (other.max_us_ > max_us_) {
      max_us_ = other.max_us_;
    }
  }

  /** Compute percentile value.
   * @param percentile Value between 0.0 and 1.0 (e.g., 0.99 for p99)
   * @return Bucket average at the given percentile, or zero if no samples */
  Duration percentile(double percentile) const
  {
    if (count_ == 0) {
      return Duration {};
    }

    uint64_t target
      = static_cast<uint64_t>(static_cast<double>(count_) * percentile);
    if (target == 0 && count_ > 0) {
      target = 1;
    }

    uint64_t cumulative = 0;
    for (size_t i = 0; i < num_buckets; ++i) {
      cumulative += buckets_[i].count;
      if (cumulative >= target) {
        if (i == overflow_bucket) {
          return std::chrono::microseconds(max_us_);
        }
        return bucket_average(i);
      }
    }
    // Unreachable if count_ > 0: target <= count_ and cumulative reaches
    // count_ after all buckets, so cumulative >= target is always satisfied.
    return std::chrono::microseconds(max_us_);
  }

  /** Return p50 (median). */
  Duration p50() const { return percentile(0.50); }

  /** Return p99. */
  Duration p99() const { return percentile(0.99); }

  /** Return p999. */
  Duration p999() const { return percentile(0.999); }

  /** Return the maximum recorded value. */
  Duration max() const { return std::chrono::microseconds(max_us_); }

  /** Return total sample count. */
  uint64_t count() const { return count_; }

  /** Reset histogram to initial state. */
  void reset()
  {
    buckets_.fill({});
    count_ = 0;
    total_sum_ = 0;
    max_us_ = 0;
  }

  /** Return overall average latency. */
  Duration average() const
  {
    if (count_ == 0) {
      return Duration {};
    }
    return std::chrono::microseconds(total_sum_ / static_cast<int64_t>(count_));
  }

  /** Return average latency within a specific bucket.
   * Returns zero if bucket is empty. */
  Duration bucket_average(size_t bucket) const
  {
    if (bucket >= num_buckets || buckets_[bucket].count == 0) {
      return Duration {};
    }
    return std::chrono::microseconds(
      buckets_[bucket].sum / static_cast<int64_t>(buckets_[bucket].count));
  }

  /** Get the upper bound of a bucket in microseconds. */
  static constexpr int64_t bucket_upper_bound(size_t bucket)
  {
    if (bucket == 0) {
      return decade_0_end;
    }
    if (bucket < decade_2_offset) {
      return decade_0_end
        + static_cast<int64_t>(bucket - decade_1_offset + 1) * decade_1_res;
    }
    if (bucket < decade_3_offset) {
      return decade_1_end
        + static_cast<int64_t>(bucket - decade_2_offset + 1) * decade_2_res;
    }
    if (bucket < decade_4_offset) {
      return decade_2_end
        + static_cast<int64_t>(bucket - decade_3_offset + 1) * decade_3_res;
    }
    if (bucket < overflow_bucket) {
      return decade_3_end
        + static_cast<int64_t>(bucket - decade_4_offset + 1) * decade_4_res;
    }
    return decade_4_end; // overflow bucket
  }

private:
  /** Map microseconds to bucket index. O(1) computation. */
  static constexpr size_t bucket_index(int64_t us)
  {
    if (us < decade_0_end) {
      return 0;
    }
    if (us < decade_1_end) {
      return decade_1_offset
        + static_cast<size_t>((us - decade_0_end) / decade_1_res);
    }
    if (us < decade_2_end) {
      return decade_2_offset
        + static_cast<size_t>((us - decade_1_end) / decade_2_res);
    }
    if (us < decade_3_end) {
      return decade_3_offset
        + static_cast<size_t>((us - decade_2_end) / decade_3_res);
    }
    if (us < decade_4_end) {
      return decade_4_offset
        + static_cast<size_t>((us - decade_3_end) / decade_4_res);
    }
    return overflow_bucket;
  }

  struct Bucket {
    uint64_t count {};
    int64_t sum {};
  };

  std::array<Bucket, num_buckets> buckets_;
  uint64_t count_ {};
  int64_t total_sum_ {};
  int64_t max_us_ {};
};

/** @class LatencyTracker
 * Tracks latency statistics using a sub-decade linear histogram with
 * a time-based rolling window.
 *
 * The rolling window consists of multiple slots, each covering a portion
 * of the window duration. When computing percentiles, all slots are merged.
 * This ensures latency spikes are detectable with sub-minute sampling
 * and eventually fade out.
 *
 * Thread safety: NOT thread-safe. Use external synchronization if needed. */
class LatencyTracker {
public:
  using Duration = Clock::duration;

  // Default: 60 second window with 6 slots (10 seconds each)
  static constexpr size_t default_num_slots = 6;
  static constexpr auto default_window_duration = std::chrono::seconds(60);

  /** Construct a LatencyTracker.
   * @param window_duration Total rolling window duration
   * @param num_slots Number of slots in the window (more = finer granularity)
   */
  explicit LatencyTracker(Duration window_duration = default_window_duration,
    size_t num_slots = default_num_slots)
    : window_duration_(window_duration)
    , num_slots_(num_slots > 0 ? num_slots : default_num_slots)
    , slot_duration_(window_duration_ / num_slots_)
    , slots_(num_slots_)
  {
  }

  /** Record a latency sample.
   * @param latency The latency duration to record
   * @param now Current time */
  void record(Duration latency, Clock::time_point now)
  {
    rotate_if_needed(now);
    slots_[current_slot_].record(latency);
    ++total_count_;
  }

  /** Get merged histogram for percentile computation.
   * Merges all slots in the rolling window. */
  LatencyHistogram merged_histogram(Clock::time_point now) const
  {
    rotate_if_needed(now);

    LatencyHistogram merged;
    for (const auto& slot : slots_) {
      merged.merge(slot);
    }
    return merged;
  }

  /** Return p50 (median) over the rolling window. */
  Duration p50(Clock::time_point now) const
  {
    return merged_histogram(now).p50();
  }

  /** Return p99 over the rolling window. */
  Duration p99(Clock::time_point now) const
  {
    return merged_histogram(now).p99();
  }

  /** Return p999 over the rolling window. */
  Duration p999(Clock::time_point now) const
  {
    return merged_histogram(now).p999();
  }

  /** Return maximum over the rolling window. */
  Duration max(Clock::time_point now) const
  {
    return merged_histogram(now).max();
  }

  /** Return sample count over the rolling window. */
  uint64_t count(Clock::time_point now) const
  {
    return merged_histogram(now).count();
  }

  /** Return average latency over the rolling window. */
  Duration average(Clock::time_point now) const
  {
    return merged_histogram(now).average();
  }

  /** Return total sample count since creation (not affected by window). */
  uint64_t total_count() const { return total_count_; }

  /** Reset all statistics to initial state. */
  void reset()
  {
    for (auto& slot : slots_) {
      slot.reset();
    }
    current_slot_ = 0;
    slot_start_time_ = Clock::time_point {};
    total_count_ = 0;
    initialized_ = false;
  }

  /** Access individual slots for logging/export. */
  const std::vector<LatencyHistogram>& slots() const { return slots_; }

  /** Get the window duration. */
  Duration window_duration() const { return window_duration_; }

  /** Get the number of slots. */
  size_t num_slots() const { return num_slots_; }

private:
  /** Rotate to next slot if current slot's time has expired. */
  void rotate_if_needed(Clock::time_point now) const
  {
    if (!initialized_) {
      slot_start_time_ = now;
      initialized_ = true;
      return;
    }

    auto elapsed = now - slot_start_time_;
    if (elapsed < slot_duration_) {
      return;
    }

    // Calculate how many slots to advance
    auto slots_to_advance = static_cast<size_t>(elapsed / slot_duration_);
    if (slots_to_advance == 0) {
      return;
    }

    // If we've advanced more than num_slots_, clear everything
    if (slots_to_advance >= num_slots_) {
      for (auto& slot : slots_) {
        slot.reset();
      }
      current_slot_ = 0;
      slot_start_time_ = now;
    } else {
      // Advance and clear old slots
      for (size_t i = 0; i < slots_to_advance; ++i) {
        current_slot_ = (current_slot_ + 1) % num_slots_;
        slots_[current_slot_].reset();
      }
      // Advance slot_start_time_ by the number of slots we advanced
      slot_start_time_ += slots_to_advance * slot_duration_;
    }
  }

  Duration window_duration_;
  size_t num_slots_;
  Duration slot_duration_;
  mutable std::vector<LatencyHistogram> slots_;
  mutable size_t current_slot_ {};
  mutable Clock::time_point slot_start_time_ {};
  mutable bool initialized_ {};
  uint64_t total_count_ {};
};

} // namespace craft

#endif // CRAFT_LATENCY_TRACKER_HPP
