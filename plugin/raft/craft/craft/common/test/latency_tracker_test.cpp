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

#include <boost/test/unit_test.hpp>

#include "craft/latency_tracker.hpp"

#include <chrono>

using namespace craft;
using namespace std::chrono;

BOOST_AUTO_TEST_CASE(histogram_empty)
{
  LatencyHistogram hist;
  BOOST_CHECK_EQUAL(hist.count(), 0u);
  BOOST_CHECK_EQUAL(hist.max().count(), 0);
  BOOST_CHECK_EQUAL(hist.p50().count(), 0);
  BOOST_CHECK_EQUAL(hist.p99().count(), 0);
  BOOST_CHECK_EQUAL(hist.p999().count(), 0);
  BOOST_CHECK_EQUAL(hist.average().count(), 0);
}

BOOST_AUTO_TEST_CASE(histogram_single_sample)
{
  LatencyHistogram hist;
  hist.record(microseconds(500));
  BOOST_CHECK_EQUAL(hist.count(), 1u);
  BOOST_CHECK_EQUAL(
      duration_cast<microseconds>(hist.max()).count(), 500);
  // Percentile now returns bucket average (exact value for single sample)
  BOOST_CHECK_EQUAL(
      duration_cast<microseconds>(hist.p50()).count(), 500);
  BOOST_CHECK_EQUAL(
      duration_cast<microseconds>(hist.average()).count(), 500);
}

BOOST_AUTO_TEST_CASE(histogram_bucket_boundaries)
{
  LatencyHistogram hist;

  // Test decade 0: 0-100us (single bucket)
  // Percentile now returns bucket average (exact value)
  hist.record(microseconds(50));
  BOOST_CHECK_EQUAL(
      duration_cast<microseconds>(hist.p50()).count(), 50);

  hist.reset();

  // Test decade 1: 100-1000us (10us resolution)
  hist.record(microseconds(150));
  BOOST_CHECK_EQUAL(
      duration_cast<microseconds>(hist.p50()).count(), 150);

  hist.reset();

  // Test decade 2: 1ms-10ms (100us resolution)
  hist.record(milliseconds(5));
  BOOST_CHECK_EQUAL(
      duration_cast<microseconds>(hist.p50()).count(), 5000);

  hist.reset();

  // Test decade 3: 10ms-100ms (1ms resolution)
  hist.record(milliseconds(50));
  BOOST_CHECK_EQUAL(
      duration_cast<microseconds>(hist.p50()).count(), 50000);

  hist.reset();

  // Test decade 4: 100ms-1000ms (10ms resolution)
  hist.record(milliseconds(500));
  BOOST_CHECK_EQUAL(
      duration_cast<microseconds>(hist.p50()).count(), 500000);

  hist.reset();

  // Test overflow bucket: >1000ms
  hist.record(milliseconds(2000));
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(hist.max()).count(), 2000);
  // Overflow bucket returns exact average
  BOOST_CHECK_EQUAL(
      duration_cast<microseconds>(hist.p50()).count(), 2000000);
}

BOOST_AUTO_TEST_CASE(histogram_percentiles)
{
  LatencyHistogram hist;

  // Record 100 samples: 1ms, 2ms, ..., 100ms
  for (int i = 1; i <= 100; ++i) {
    hist.record(milliseconds(i));
  }

  BOOST_CHECK_EQUAL(hist.count(), 100u);

  // p50 should be around 50ms
  auto p50 = duration_cast<milliseconds>(hist.p50());
  BOOST_CHECK_GE(p50.count(), 50);
  BOOST_CHECK_LE(p50.count(), 52);

  // p99 should be around 99ms
  auto p99 = duration_cast<milliseconds>(hist.p99());
  BOOST_CHECK_GE(p99.count(), 99);
  BOOST_CHECK_LE(p99.count(), 101);

  // max should be 100ms
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(hist.max()).count(), 100);
}

BOOST_AUTO_TEST_CASE(histogram_merge)
{
  LatencyHistogram hist1;
  LatencyHistogram hist2;

  hist1.record(milliseconds(10));
  hist1.record(milliseconds(20));

  hist2.record(milliseconds(30));
  hist2.record(milliseconds(40));

  hist1.merge(hist2);

  BOOST_CHECK_EQUAL(hist1.count(), 4u);
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(hist1.max()).count(), 40);
  // Average: (10+20+30+40)/4 = 25ms
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(hist1.average()).count(), 25);
}

BOOST_AUTO_TEST_CASE(histogram_average_and_bucket_average)
{
  LatencyHistogram hist;

  // Record samples in the same bucket (1ms-10ms range, 100us resolution)
  hist.record(milliseconds(2));  // 2000us
  hist.record(milliseconds(3));  // 3000us
  hist.record(milliseconds(4));  // 4000us

  // Overall average: (2000+3000+4000)/3 = 3000us = 3ms
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(hist.average()).count(), 3);

  // Record samples in different buckets
  hist.reset();
  hist.record(microseconds(500));   // bucket in 100-1000us range
  hist.record(microseconds(600));   // same bucket range
  hist.record(milliseconds(50));    // bucket in 10-100ms range
  hist.record(milliseconds(60));    // same bucket range

  // Overall average: (500+600+50000+60000)/4 = 27775us
  BOOST_CHECK_EQUAL(
      duration_cast<microseconds>(hist.average()).count(), 27775);
}

BOOST_AUTO_TEST_CASE(tracker_empty)
{
  LatencyTracker tracker;
  Clock::time_point now{};
  BOOST_CHECK_EQUAL(tracker.count(now), 0u);
  BOOST_CHECK_EQUAL(tracker.total_count(), 0u);
  BOOST_CHECK_EQUAL(tracker.max(now).count(), 0);
  BOOST_CHECK_EQUAL(tracker.average(now).count(), 0);
}

BOOST_AUTO_TEST_CASE(tracker_record_samples)
{
  LatencyTracker tracker;
  Clock::time_point now{};

  tracker.record(milliseconds(10), now);
  tracker.record(milliseconds(20), now);
  tracker.record(milliseconds(30), now);

  BOOST_CHECK_EQUAL(tracker.count(now), 3u);
  BOOST_CHECK_EQUAL(tracker.total_count(), 3u);
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(tracker.max(now)).count(), 30);
  // Average: (10+20+30)/3 = 20ms
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(tracker.average(now)).count(), 20);
}

BOOST_AUTO_TEST_CASE(tracker_rolling_window_rotation)
{
  // 60 second window with 6 slots = 10 seconds per slot
  LatencyTracker tracker(seconds(60), 6);

  Clock::time_point now{};

  // Record in first slot
  tracker.record(milliseconds(100), now);
  BOOST_CHECK_EQUAL(tracker.count(now), 1u);

  // Advance 10 seconds (next slot)
  now += seconds(10);
  tracker.record(milliseconds(200), now);
  BOOST_CHECK_EQUAL(tracker.count(now), 2u);

  // Advance 50 more seconds (total 60s, first slot should be cleared)
  now += seconds(50);
  tracker.record(milliseconds(300), now);
  // Only 2 samples should remain (slot 1 cleared, slot 2 and new slot)
  BOOST_CHECK_EQUAL(tracker.count(now), 2u);

  // But total_count should still be 3
  BOOST_CHECK_EQUAL(tracker.total_count(), 3u);
}

BOOST_AUTO_TEST_CASE(tracker_window_clear_on_long_gap)
{
  LatencyTracker tracker(seconds(60), 6);
  Clock::time_point now{};

  tracker.record(milliseconds(100), now);
  BOOST_CHECK_EQUAL(tracker.count(now), 1u);

  // Advance more than window duration
  now += seconds(120);
  tracker.record(milliseconds(200), now);

  // Only the new sample should be in the window
  BOOST_CHECK_EQUAL(tracker.count(now), 1u);
  BOOST_CHECK_EQUAL(tracker.total_count(), 2u);
}

BOOST_AUTO_TEST_CASE(tracker_percentiles)
{
  LatencyTracker tracker;
  Clock::time_point now{};

  // Record samples with known distribution
  for (int i = 1; i <= 100; ++i) {
    tracker.record(milliseconds(i), now);
  }

  auto p50 = duration_cast<milliseconds>(tracker.p50(now));
  auto p99 = duration_cast<milliseconds>(tracker.p99(now));
  auto p999 = duration_cast<milliseconds>(tracker.p999(now));

  BOOST_CHECK_GE(p50.count(), 50);
  BOOST_CHECK_LE(p50.count(), 52);

  BOOST_CHECK_GE(p99.count(), 99);
  BOOST_CHECK_LE(p99.count(), 101);

  BOOST_CHECK_GE(p999.count(), 99);
  BOOST_CHECK_LE(p999.count(), 101);
}

BOOST_AUTO_TEST_CASE(tracker_reset)
{
  LatencyTracker tracker;
  Clock::time_point now{};

  tracker.record(milliseconds(100), now);
  BOOST_CHECK_EQUAL(tracker.count(now), 1u);

  tracker.reset();

  BOOST_CHECK_EQUAL(tracker.count(now), 0u);
  BOOST_CHECK_EQUAL(tracker.total_count(), 0u);
}

BOOST_AUTO_TEST_CASE(tracker_merged_histogram)
{
  LatencyTracker tracker(seconds(60), 6);
  Clock::time_point now{};

  // Record in different slots
  tracker.record(milliseconds(10), now);
  now += seconds(10);
  tracker.record(milliseconds(20), now);
  now += seconds(10);
  tracker.record(milliseconds(30), now);

  auto merged = tracker.merged_histogram(now);
  BOOST_CHECK_EQUAL(merged.count(), 3u);
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(merged.max()).count(), 30);
}

// Tests for percentile behavior with few samples and overflow bucket

BOOST_AUTO_TEST_CASE(histogram_overflow_bucket_returns_max)
{
  LatencyHistogram hist;

  // Single sample in overflow bucket (>1s)
  hist.record(milliseconds(2500));
  BOOST_CHECK_EQUAL(hist.count(), 1u);
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(hist.max()).count(), 2500);
  // p50 should return max_us_ for overflow bucket
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(hist.p50()).count(), 2500);
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(hist.p99()).count(), 2500);

  // Add another overflow sample with different value
  hist.record(milliseconds(5000));
  BOOST_CHECK_EQUAL(hist.count(), 2u);
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(hist.max()).count(), 5000);
  // Percentile returns max (5000ms), not bucket average (3750ms)
  BOOST_CHECK_EQUAL(
      duration_cast<milliseconds>(hist.p99()).count(), 5000);
}

BOOST_AUTO_TEST_CASE(histogram_p99_with_few_samples)
{
  LatencyHistogram hist;

  // With only 10 samples, p99 targets sample 10 (floor of 9.9)
  // Samples 1-9ms are in decade 2 (1ms-10ms, 100us resolution)
  // Sample 10ms is exactly at decade_2_end, goes to decade 3
  for (int i = 1; i <= 10; ++i) {
    hist.record(milliseconds(i));
  }

  BOOST_CHECK_EQUAL(hist.count(), 10u);

  // p99 with 10 samples: target = floor(10 * 0.99) = 9
  // 9th sample is 9ms, bucket average is 9ms
  auto p99 = duration_cast<milliseconds>(hist.p99());
  BOOST_CHECK_EQUAL(p99.count(), 9);
}

BOOST_AUTO_TEST_CASE(histogram_p999_with_few_samples)
{
  LatencyHistogram hist;

  // With only 10 samples, p999 targets sample 9 (floor of 9.99)
  // 10ms, 20ms, ..., 100ms - all in decade 3 (10-100ms, 1ms resolution)
  // except 100ms which is at decade_3_end, goes to decade 4
  for (int i = 1; i <= 10; ++i) {
    hist.record(milliseconds(i * 10));
  }

  BOOST_CHECK_EQUAL(hist.count(), 10u);

  // p999 with 10 samples: target = floor(10 * 0.999) = 9
  // 9th sample is 90ms
  auto p999 = duration_cast<milliseconds>(hist.p999());
  BOOST_CHECK_EQUAL(p999.count(), 90);
}

BOOST_AUTO_TEST_CASE(histogram_single_sample_in_overflow)
{
  LatencyHistogram hist;

  // Single very large sample
  hist.record(seconds(10));  // 10 seconds
  BOOST_CHECK_EQUAL(hist.count(), 1u);
  BOOST_CHECK_EQUAL(
      duration_cast<seconds>(hist.max()).count(), 10);

  // All percentiles should return max for single overflow sample
  BOOST_CHECK_EQUAL(
      duration_cast<seconds>(hist.p50()).count(), 10);
  BOOST_CHECK_EQUAL(
      duration_cast<seconds>(hist.p99()).count(), 10);
  BOOST_CHECK_EQUAL(
      duration_cast<seconds>(hist.p999()).count(), 10);
}

BOOST_AUTO_TEST_CASE(histogram_mixed_normal_and_overflow)
{
  LatencyHistogram hist;

  // 99 samples at 10ms, 1 sample at 5 seconds (overflow)
  // 10ms is exactly at decade_2_end, goes to decade 3 bucket
  for (int i = 0; i < 99; ++i) {
    hist.record(milliseconds(10));
  }
  hist.record(seconds(5));

  BOOST_CHECK_EQUAL(hist.count(), 100u);
  BOOST_CHECK_EQUAL(
      duration_cast<seconds>(hist.max()).count(), 5);

  // p99: target = floor(100 * 0.99) = 99, hits 99th sample (10ms bucket)
  auto p99 = duration_cast<milliseconds>(hist.p99());
  BOOST_CHECK_EQUAL(p99.count(), 10);

  // p999: target = floor(100 * 0.999) = 99, still in 10ms bucket
  // Need 1000 samples for p999 to reach the 100th sample
  auto p999 = duration_cast<milliseconds>(hist.p999());
  BOOST_CHECK_EQUAL(p999.count(), 10);
}

BOOST_AUTO_TEST_CASE(histogram_two_samples_different_buckets)
{
  LatencyHistogram hist;

  // Two samples in different buckets
  hist.record(microseconds(500));   // decade 1 (100-1000us)
  hist.record(milliseconds(50));    // decade 3 (10-100ms)

  BOOST_CHECK_EQUAL(hist.count(), 2u);

  // p50: target = floor(2 * 0.50) = 1, first bucket (500us)
  auto p50 = duration_cast<microseconds>(hist.p50());
  BOOST_CHECK_EQUAL(p50.count(), 500);

  // p99: target = floor(2 * 0.99) = 1, still first bucket (500us)
  // With only 2 samples, p99 can't reach the second sample
  auto p99 = duration_cast<microseconds>(hist.p99());
  BOOST_CHECK_EQUAL(p99.count(), 500);
}

BOOST_AUTO_TEST_CASE(histogram_overflow_returns_max_not_average)
{
  LatencyHistogram hist;

  // Multiple samples in overflow bucket with varying values
  hist.record(seconds(2));   // 2000000us
  hist.record(seconds(3));   // 3000000us
  hist.record(seconds(10));  // 10000000us - this is max

  BOOST_CHECK_EQUAL(hist.count(), 3u);
  BOOST_CHECK_EQUAL(
      duration_cast<seconds>(hist.max()).count(), 10);

  // All percentiles should return max (10s), not average (5s)
  BOOST_CHECK_EQUAL(
      duration_cast<seconds>(hist.p50()).count(), 10);
  BOOST_CHECK_EQUAL(
      duration_cast<seconds>(hist.p99()).count(), 10);
}

BOOST_AUTO_TEST_CASE(histogram_p999_reaches_overflow)
{
  LatencyHistogram hist;

  // 999 samples at 10ms, 1 sample at 5 seconds (overflow)
  for (int i = 0; i < 999; ++i) {
    hist.record(milliseconds(10));
  }
  hist.record(seconds(5));

  BOOST_CHECK_EQUAL(hist.count(), 1000u);

  // p99: target = floor(1000 * 0.99) = 990, in 10ms bucket
  auto p99 = duration_cast<milliseconds>(hist.p99());
  BOOST_CHECK_EQUAL(p99.count(), 10);

  // p999: target = floor(1000 * 0.999) = 999, still in 10ms bucket
  auto p999 = duration_cast<milliseconds>(hist.p999());
  BOOST_CHECK_EQUAL(p999.count(), 10);

  // Add two more overflow samples to push p999 into overflow
  // Need cumulative in 10ms bucket (999) < target for overflow to be hit
  // 1002 * 0.999 = 1000.998 -> target = 1000 > 999, hits overflow
  hist.record(seconds(7));
  hist.record(seconds(8));
  BOOST_CHECK_EQUAL(hist.count(), 1002u);
  BOOST_CHECK_EQUAL(
      duration_cast<seconds>(hist.max()).count(), 8);

  // p999: target = floor(1002 * 0.999) = 1000, hits overflow bucket
  // Should return max (8s)
  auto p999_overflow = duration_cast<seconds>(hist.p999());
  BOOST_CHECK_EQUAL(p999_overflow.count(), 8);
}
