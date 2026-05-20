/* Copyright (C) 2026 MariaDB plc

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

#include <my_global.h>
#include "mariadb.h"
#include "mysqld.h" // encrypt_binlog
#include "scope.h" // SCOPE_EXIT

#include <mysql/service_encryption.h>
#include <mysql/service_my_crypt.h> // MY_AES_MAX_KEY_LENGTH

#include "raft_encryption.h"
#include "raft_server_manager.h"
#include "raft_logger.h"

#include <openssl/crypto.h> // OPENSSL_cleanse

#include <climits> // UINT_MAX
#include <cstring>
#include <string>
#include <utility>
#include <vector>

bool raft_binlog_encryption_enabled= false;

namespace
{
// Hex-encode directly into the caller-provided string. Unlike a
// std::ostringstream-based encoder, this leaves no intermediate heap buffer
// holding key material: 'out' is the only copy, owned by the caller, which
// can OPENSSL_cleanse() it before it is freed. 'out' is sized to exactly
// len*2 bytes and every byte is overwritten.
void hex_encode(const unsigned char *data, unsigned int len, std::string &out)
{
  static const char hex_chars[]= "0123456789abcdef";
  out.resize(len * 2);
  for (unsigned int i= 0; i < len; ++i)
  {
    out[i * 2]= hex_chars[data[i] >> 4];
    out[i * 2 + 1]= hex_chars[data[i] & 0x0F];
  }
}

// Fetch the (key_id, key_version) key bytes from the MariaDB encryption
// plugin, hex-encode and push to the Raft server. Returns true on success.
// A missing (plugin returns non-zero) or invalid (out of range) key is
// treated as a warning, not a fatal error, per DATA-AT-REST_ENCRYPTION.md
// Section 4.3.
bool fetch_and_push_key(long long key_id, long long key_version)
{
  // These arrive as 64-bit values (the Raft server marshals them as JSON
  // integers) but the encryption plugin API takes unsigned int. Reject
  // anything that would not survive the narrowing cast below rather than
  // silently wrapping it.
  if (key_id < 0 || key_id > UINT_MAX ||
      key_version < 0 || key_version > UINT_MAX)
  {
    raft::log_warn() << "Encryption key (key_id=" << key_id
                     << ", key_version=" << key_version
                     << ") is outside the 32-bit range accepted by the "
                        "encryption plugin; skipping";
    return false;
  }

  unsigned char key[MY_AES_MAX_KEY_LENGTH];
  SCOPE_EXIT([&key] { OPENSSL_cleanse(key, sizeof(key)); });
  unsigned int key_length= sizeof(key);

  unsigned int rc= encryption_key_get(
      static_cast<unsigned int>(key_id),
      static_cast<unsigned int>(key_version),
      key, &key_length);
  if (rc != 0)
  {
    raft::log_warn() << "Encryption key (key_id=" << key_id
                     << ", key_version=" << key_version
                     << ") unavailable from MariaDB encryption plugin (rc="
                     << rc << "); continuing without it";
    OPENSSL_cleanse(key, sizeof(key));
    return false;
  }

  std::string hex_key;
  SCOPE_EXIT([&hex_key] {
    if (!hex_key.empty())
      OPENSSL_cleanse(&hex_key[0], hex_key.size());
  });
  hex_encode(key, key_length, hex_key);
  OPENSSL_cleanse(key, sizeof(key));

  int err= Raft_replication_server_manager::set_encryption_key_command(
      key_id, key_version, hex_key);

  // Wipe the hex form before it is freed by the string destructor.
  if (!hex_key.empty())
    OPENSSL_cleanse(&hex_key[0], hex_key.size());

  if (err != 0)
  {
    raft::log_error() << "Failed to push encryption key (key_id=" << key_id
                      << ", key_version=" << key_version
                      << ") to Raft server, error " << err;
    return false;
  }
  return true;
}
} // namespace

bool raft_setup_encryption_keys()
{
  std::vector<std::pair<long long, long long>> used_keys;
  int err= Raft_replication_server_manager::get_used_encryption_keys(used_keys);
  if (err != 0)
  {
    raft::log_error()
        << "Failed to query used encryption keys from Raft server: "
        << err;
    return false;
  }

  for (const auto &kv : used_keys)
  {
    // Per design (DATA-AT-REST_ENCRYPTION.md Section 4.3), a missing key is
    // not fatal: an unrecoverable logfile will be skipped at open time.
    fetch_and_push_key(kv.first, kv.second);
  }

  // Cache encrypt_binlog so raft_service.cc::make_start_params() can read it
  // without pulling in <mysqld.h>.
  raft_binlog_encryption_enabled= (encrypt_binlog != 0);

  if (raft_binlog_encryption_enabled)
  {
    unsigned int latest=
        encryption_key_get_latest_version(ENCRYPTION_KEY_SYSTEM_DATA);
    if (latest == ENCRYPTION_KEY_VERSION_INVALID)
    {
      raft::log_error()
          << "encrypt_binlog is ON but the encryption plugin is not loaded or "
             "returned no valid latest version for the system data key. "
             "Make sure encryption plugin is loaded before raft plugin";
      return false;
    }
    if (latest == ENCRYPTION_KEY_NOT_ENCRYPTED)
    {
      // The key-management plugin says the system-data key must not be
      // encrypted. The binary log handles this by writing plaintext (see
      // sql/log.cc), so mirror it for the Raft logs: turn encryption off rather
      // than leave the server told to encrypt with no current key. This must
      // update the flag before make_start_params() passes it to the server as
      // encryption_enable, and it keeps the rotation poll from starting.
      raft::log_warn()
          << "encrypt_binlog is ON but the system data key is reported as "
             "not encrypted; Raft logs will not be encrypted";
      raft_binlog_encryption_enabled= false;
    }
    else if (!fetch_and_push_key(ENCRYPTION_KEY_SYSTEM_DATA, latest))
    {
      raft::log_error()
          << "encrypt_binlog is ON but the current binlog master key could "
             "not be pushed to the Raft server";
      return false;
    }
  }

  return true;
}
