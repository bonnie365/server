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

#include "craft/exception.hpp"
#include "craft/rest_handshake.hpp"
#include "craft/rest.hpp"

BOOST_AUTO_TEST_CASE(rest_handshake_get_param)
{
  auto query_kv = craft::rest::parse_query("key1=value1&key2=value2");
  BOOST_REQUIRE(craft::RestHandshake::get_param(query_kv, "key1") == "value1");
  BOOST_REQUIRE(craft::RestHandshake::get_param(query_kv, "key2") == "value2");
  BOOST_REQUIRE(craft::RestHandshake::get_param(query_kv, "key3") == "");
}

BOOST_AUTO_TEST_CASE(rest_handshake_get_param_int)
{
  auto query_kv = craft::rest::parse_query("version=1&min_v=0");
  BOOST_REQUIRE(craft::RestHandshake::get_param_int(query_kv, "version", 0) == 1);
  BOOST_REQUIRE(craft::RestHandshake::get_param_int(query_kv, "min_v", 0) == 0);
  BOOST_REQUIRE(craft::RestHandshake::get_param_int(query_kv, "missing", 5) == 5);
  BOOST_REQUIRE(craft::RestHandshake::get_param_int(query_kv, "invalid", 5) == 5);
}

BOOST_AUTO_TEST_CASE(rest_handshake_base64_encode_decode)
{
  const std::string original = "test string";
  auto encoded = craft::RestHandshake::base64_encode(original);
  auto decoded = craft::RestHandshake::base64_decode(encoded);
  BOOST_REQUIRE(decoded == original);
}

// Length mod 4 == 1 after stripping '=' cannot come from any valid
// base64 encoding. Boost's transform_width<binary_from_base64, 8, 6>
// can read past end() on such input, so the decoder must reject it
// up front rather than rely on Boost throwing.
BOOST_AUTO_TEST_CASE(rest_handshake_base64_rejects_invalid_length)
{
  // Single base64 char (length 1, mod 4 == 1). Also try common
  // padded forms that still trim to length 1 mod 4.
  BOOST_CHECK_THROW(craft::RestHandshake::base64_decode("A"),
                    craft::RuntimeError);
  BOOST_CHECK_THROW(craft::RestHandshake::base64_decode("A==="),
                    craft::RuntimeError);
  BOOST_CHECK_THROW(craft::RestHandshake::base64_decode("AAAAA"),
                    craft::RuntimeError);

  // Sanity: empty input is valid (decodes to empty), and lengths
  // mod 4 in {0, 2, 3} must continue to succeed.
  BOOST_CHECK_NO_THROW(craft::RestHandshake::base64_decode(""));
  BOOST_CHECK_NO_THROW(craft::RestHandshake::base64_decode("QQ=="));   // "A"
  BOOST_CHECK_NO_THROW(craft::RestHandshake::base64_decode("QUI="));   // "AB"
  BOOST_CHECK_NO_THROW(craft::RestHandshake::base64_decode("QUJD"));   // "ABC"
}

BOOST_AUTO_TEST_CASE(rest_handshake_version_negotiation)
{
  auto query_kv = craft::rest::parse_query("v=1&min_v=1");
  auto result = craft::RestHandshake::negotiate_version(query_kv, 1, 1);
  BOOST_REQUIRE(result.success);
  BOOST_REQUIRE(result.negotiated_version == 1);

  // Client max version above server max: with no min_v, client_min defaults
  // to server_min, so the ranges overlap on the server max and negotiation
  // must succeed at server_max_version.
  query_kv = craft::rest::parse_query("v=2");
  result = craft::RestHandshake::negotiate_version(query_kv, 1, 1);
  BOOST_REQUIRE(result.success);
  BOOST_REQUIRE(result.negotiated_version == 1);

  // Client max version below server min: no overlap, must fail.
  query_kv = craft::rest::parse_query("v=0");
  result = craft::RestHandshake::negotiate_version(query_kv, 1, 1);
  BOOST_REQUIRE(!result.success);

  // Client min version above server max: no overlap, must fail.
  query_kv = craft::rest::parse_query("v=1&min_v=2");
  result = craft::RestHandshake::negotiate_version(query_kv, 1, 1);
  BOOST_REQUIRE(!result.success);
}

BOOST_AUTO_TEST_CASE(rest_handshake_version_negotiation_range_overlap)
{
  // Client supports [2,5], server supports [1,3]: overlap is [2,3], pick 3.
  auto query_kv = craft::rest::parse_query("v=5&min_v=2");
  auto result = craft::RestHandshake::negotiate_version(query_kv, 1, 3);
  BOOST_REQUIRE(result.success);
  BOOST_REQUIRE(result.negotiated_version == 3);

  // Client supports [1,3], server supports [1,5]: pick client max (3).
  query_kv = craft::rest::parse_query("v=3&min_v=1");
  result = craft::RestHandshake::negotiate_version(query_kv, 1, 5);
  BOOST_REQUIRE(result.success);
  BOOST_REQUIRE(result.negotiated_version == 3);

  // Client supports [3,3], server supports [1,5]: exact pick at 3.
  query_kv = craft::rest::parse_query("v=3&min_v=3");
  result = craft::RestHandshake::negotiate_version(query_kv, 1, 5);
  BOOST_REQUIRE(result.success);
  BOOST_REQUIRE(result.negotiated_version == 3);

  // Client supports [4,5], server supports [1,3]: no overlap, must fail.
  query_kv = craft::rest::parse_query("v=5&min_v=4");
  result = craft::RestHandshake::negotiate_version(query_kv, 1, 3);
  BOOST_REQUIRE(!result.success);

  // Client supports [1,2], server supports [3,5]: no overlap, must fail.
  query_kv = craft::rest::parse_query("v=2&min_v=1");
  result = craft::RestHandshake::negotiate_version(query_kv, 3, 5);
  BOOST_REQUIRE(!result.success);
}

BOOST_AUTO_TEST_CASE(rest_handshake_build_success_response)
{
  auto response = craft::RestHandshake::build_success_response({
    {"status", "success"},
    {"version", "1"}
  });
  BOOST_REQUIRE(response.find("\"status\":\"success\"") != std::string::npos);
  BOOST_REQUIRE(response.find("\"version\":\"1\"") != std::string::npos);
  BOOST_REQUIRE(response.back() == '\n');
}

BOOST_AUTO_TEST_CASE(rest_handshake_build_error_response)
{
  auto response = craft::RestHandshake::build_error_response("test error");
  BOOST_REQUIRE(response.find("\"status\":\"error\"") != std::string::npos);
  BOOST_REQUIRE(response.find("\"message\":\"test error\"") != std::string::npos);
  BOOST_REQUIRE(response.back() == '\n');
}

BOOST_AUTO_TEST_CASE(rest_handshake_validate_cluster_name)
{
  // When server has no cluster name, client must also not send one
  auto query_kv = craft::rest::parse_query("cluster_name=test");
  BOOST_REQUIRE(!craft::RestHandshake::validate_cluster_name(query_kv, std::nullopt));

  // When server has no cluster name and client sends none, it's valid
  query_kv = craft::rest::parse_query("");
  BOOST_REQUIRE(craft::RestHandshake::validate_cluster_name(query_kv, std::nullopt));

  // When server has cluster name, client must match
  query_kv = craft::rest::parse_query("cluster_name=test");
  BOOST_REQUIRE(craft::RestHandshake::validate_cluster_name(query_kv, "test"));
  BOOST_REQUIRE(!craft::RestHandshake::validate_cluster_name(query_kv, "other"));
}

BOOST_AUTO_TEST_CASE(rest_handshake_get_param_uint64)
{
  auto query_kv = craft::rest::parse_query("caps=0&big=18446744073709551615");
  BOOST_REQUIRE(craft::RestHandshake::get_param_uint64(query_kv, "caps", 99) == 0);
  BOOST_REQUIRE(craft::RestHandshake::get_param_uint64(query_kv, "big", 0) == 18446744073709551615ULL);
  BOOST_REQUIRE(craft::RestHandshake::get_param_uint64(query_kv, "missing", 42) == 42);

  // Invalid value returns default
  query_kv = craft::rest::parse_query("invalid=abc");
  BOOST_REQUIRE(craft::RestHandshake::get_param_uint64(query_kv, "invalid", 100) == 100);
}

BOOST_AUTO_TEST_CASE(rest_handshake_capability_negotiation_no_caps)
{
  // No caps parameter - defaults to CAP_NONE
  auto query_kv = craft::rest::parse_query("v=1");
  auto result = craft::RestHandshake::negotiate_capabilities(query_kv, craft::CAP_NONE);
  BOOST_REQUIRE(result.client_caps == craft::CAP_NONE);
  BOOST_REQUIRE(result.negotiated_caps == craft::CAP_NONE);
}

BOOST_AUTO_TEST_CASE(rest_handshake_capability_negotiation_zero_caps)
{
  // Explicit caps=0
  auto query_kv = craft::rest::parse_query("v=1&caps=0");
  auto result = craft::RestHandshake::negotiate_capabilities(query_kv, craft::CAP_NONE);
  BOOST_REQUIRE(result.client_caps == 0);
  BOOST_REQUIRE(result.negotiated_caps == 0);
}

BOOST_AUTO_TEST_CASE(rest_handshake_capability_negotiation_intersection)
{
  // Test capability intersection (bitwise AND)
  // Client has caps 0x03 (bits 0 and 1), server has caps 0x05 (bits 0 and 2)
  // Negotiated should be 0x01 (only bit 0 in common)
  auto query_kv = craft::rest::parse_query("caps=3");
  craft::Capabilities server_caps = 5;
  auto result = craft::RestHandshake::negotiate_capabilities(query_kv, server_caps);
  BOOST_REQUIRE(result.client_caps == 3);
  BOOST_REQUIRE(result.negotiated_caps == 1);
}

BOOST_AUTO_TEST_CASE(rest_handshake_capability_negotiation_no_overlap)
{
  // No capability overlap
  auto query_kv = craft::rest::parse_query("caps=2");
  craft::Capabilities server_caps = 1;
  auto result = craft::RestHandshake::negotiate_capabilities(query_kv, server_caps);
  BOOST_REQUIRE(result.client_caps == 2);
  BOOST_REQUIRE(result.negotiated_caps == 0);
}

BOOST_AUTO_TEST_CASE(rest_handshake_capability_negotiation_full_overlap)
{
  // Full capability overlap
  auto query_kv = craft::rest::parse_query("caps=7");
  craft::Capabilities server_caps = 7;
  auto result = craft::RestHandshake::negotiate_capabilities(query_kv, server_caps);
  BOOST_REQUIRE(result.client_caps == 7);
  BOOST_REQUIRE(result.negotiated_caps == 7);
}

BOOST_AUTO_TEST_CASE(rest_handshake_caps_to_string)
{
  BOOST_REQUIRE(craft::RestHandshake::caps_to_string(0) == "0");
  BOOST_REQUIRE(craft::RestHandshake::caps_to_string(1) == "1");
  BOOST_REQUIRE(craft::RestHandshake::caps_to_string(255) == "255");
  BOOST_REQUIRE(craft::RestHandshake::caps_to_string(18446744073709551615ULL) == "18446744073709551615");
}
