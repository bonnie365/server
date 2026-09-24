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

/** @file ssl_config_test.cpp
 *
 * The posture a configuration resolves to.
 */

#include "craft/ssl_config.hpp"

#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(tls_mode_names_round_trip)
{
  for (const auto mode : { craft::TlsMode::disabled, craft::TlsMode::encrypt,
         craft::TlsMode::verify_ca }) {
    const char* const name = craft::tls_mode_to_string(mode);
    const auto parsed = craft::tls_mode_from_string(name);
    BOOST_REQUIRE(parsed.has_value());
    BOOST_CHECK(*parsed == mode);
  }
}

BOOST_AUTO_TEST_CASE(tls_mode_names_are_case_insensitive)
{
  /* The same name travels from a my.cnf option, where it is conventionally
     spelled in upper case, down to tls_mode_from_string(). */
  for (const char* spelling : { "verify_ca", "VERIFY_CA", "Verify_Ca" }) {
    const auto parsed = craft::tls_mode_from_string(spelling);
    BOOST_REQUIRE_MESSAGE(parsed.has_value(), spelling);
    BOOST_CHECK(*parsed == craft::TlsMode::verify_ca);
  }
}

BOOST_AUTO_TEST_CASE(tls_mode_unknown_name_is_not_guessed)
{
  /* A name this build does not know must not resolve to something weaker
     that happens to be nearby: the caller has to be told it was rejected. */
  for (const char* spelling : { "", "verify", "verify_peer", "on", "yes",
         "1", "required", "tls" }) {
    BOOST_CHECK_MESSAGE(
      !craft::tls_mode_from_string(spelling).has_value(), spelling);
  }
}

/** The compatibility table: what the older settings translate into when no
 * mode is stated. */
BOOST_AUTO_TEST_CASE(tls_mode_derived_from_legacy_settings)
{
  craft::SslConfig config;

  // have_ssl = false -> disabled, whatever verify_server_cert says.
  config.verify_server_cert = false;
  BOOST_CHECK(craft::resolve_tls_mode(config, false) == craft::TlsMode::disabled);
  config.verify_server_cert = true;
  BOOST_CHECK(craft::resolve_tls_mode(config, false) == craft::TlsMode::disabled);

  // have_ssl = true -> verify_server_cert decides.
  config.verify_server_cert = false;
  BOOST_CHECK(craft::resolve_tls_mode(config, true) == craft::TlsMode::encrypt);
  config.verify_server_cert = true;
  BOOST_CHECK(craft::resolve_tls_mode(config, true) == craft::TlsMode::verify_ca);
}

/** An explicit mode wins, even without have_ssl. */
BOOST_AUTO_TEST_CASE(tls_mode_explicit_overrides_legacy_settings)
{
  craft::SslConfig config;

  config.tls_mode = craft::TlsMode::verify_ca;
  config.verify_server_cert = false;
  BOOST_CHECK(craft::resolve_tls_mode(config, false) == craft::TlsMode::verify_ca);
  BOOST_CHECK(craft::resolve_tls_mode(config, true) == craft::TlsMode::verify_ca);

  config.tls_mode = craft::TlsMode::disabled;
  config.verify_server_cert = true;
  BOOST_CHECK(craft::resolve_tls_mode(config, true) == craft::TlsMode::disabled);

  config.tls_mode = craft::TlsMode::encrypt;
  BOOST_CHECK(craft::resolve_tls_mode(config, true) == craft::TlsMode::encrypt);
}

/** Only verify_ca authenticates the peer, and that is what decides whether a
 * startup warning is owed. */
BOOST_AUTO_TEST_CASE(tls_mode_unauthenticated_modes_are_named)
{
  BOOST_CHECK(craft::tls_mode_is_unauthenticated(craft::TlsMode::disabled));
  BOOST_CHECK(craft::tls_mode_is_unauthenticated(craft::TlsMode::encrypt));
  BOOST_CHECK(!craft::tls_mode_is_unauthenticated(craft::TlsMode::verify_ca));
}
