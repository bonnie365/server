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

#include "craft/ssl_config.hpp"

#include <algorithm>
#include <cctype>

const char* craft::tls_mode_to_string(TlsMode mode) noexcept
{
  switch (mode) {
  case TlsMode::disabled:  return "disabled";
  case TlsMode::encrypt:   return "encrypt";
  case TlsMode::verify_ca: return "verify_ca";
  }
  return "unknown";
}

/** Case insensitive comparison of a mode name. The same name travels from a
 * my.cnf option, where it is conventionally spelled VERIFY_CA, down to
 * tls_mode_from_string(). */
static bool tls_mode_name_equals(
  std::string_view name, std::string_view mode_name) noexcept
{
  return std::equal(name.begin(), name.end(), mode_name.begin(),
    mode_name.end(), [](unsigned char a, unsigned char b) {
      return std::tolower(a) == std::tolower(b);
    });
}

std::optional<craft::TlsMode> craft::tls_mode_from_string(
  std::string_view name) noexcept
{
  if (tls_mode_name_equals(name, "disabled"))  return TlsMode::disabled;
  if (tls_mode_name_equals(name, "encrypt"))   return TlsMode::encrypt;
  if (tls_mode_name_equals(name, "verify_ca")) return TlsMode::verify_ca;
  return std::nullopt;
}

craft::TlsMode craft::resolve_tls_mode(
  const SslConfig& config, bool have_ssl) noexcept
{
  if (config.tls_mode.has_value()) {
    return *config.tls_mode;
  }
  if (!have_ssl) {
    return TlsMode::disabled;
  }
  return config.verify_server_cert ? TlsMode::verify_ca : TlsMode::encrypt;
}
