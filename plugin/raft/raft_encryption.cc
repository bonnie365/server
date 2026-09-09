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
#include <condition_variable>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

bool raft_encryption_configured= false;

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
bool fetch_and_push_key(long long key_id, long long key_version)
{
  // These arrive as 64-bit values (the Raft server marshals them as JSON
  // integers) but the encryption plugin API takes unsigned int. Reject
  // anything that would not survive the narrowing cast below rather than
  // silently wrapping it.
  if (key_id < 0 || key_id > UINT_MAX ||
      key_version < 0 || key_version > UINT_MAX)
  {
    raft::log_error() << "Encryption key (key_id=" << key_id
                      << ", key_version=" << key_version
                      << ") is outside the 32-bit range accepted by the "
                         "encryption plugin";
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
    raft::log_error() << "Encryption key (key_id=" << key_id
                      << ", key_version=" << key_version
                      << ") unavailable from MariaDB encryption plugin (rc="
                      << rc << ")";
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

// Toggle the Raft server's "encrypt newly created logfiles" policy via
// SET_ENCRYPTION_ENABLE. Independent of key material -- enabling requires a
// master key to already have been pushed (the server rejects it otherwise),
// disabling never needs one. Logs and returns false on failure; never fatal,
// matching the permissive treatment of encryption key errors elsewhere here.
bool push_encryption_enable(bool enable)
{
  int err= Raft_replication_server_manager::set_encryption_enable_command(enable);
  if (err != 0)
  {
    raft::log_error() << "Failed to " << (enable ? "enable" : "disable")
                      << " Raft log encryption, error " << err;
    return false;
  }
  return true;
}

// The system-data key version and Raft-server encryption state that
// raft_setup_encryption_keys() actually pushed, captured so
// raft_start_key_rotation_poll() can seed the poll thread from what was
// really communicated to the Raft server. The poll thread must NOT instead
// re-query encryption_key_get_latest_version() itself at thread-start time:
// a rotation could happen in the gap between raft_setup_encryption_keys()'s
// push and the new thread actually running its first statement, and a fresh
// query at that point could already observe the rotated version -- which
// would then be silently adopted as the poll's "already pushed" seed and
// never actually get pushed, since the poll loop only pushes on a change
// relative to its seed.
//
// No lock is needed for this one-time handoff: both variables are written
// on the plugin-init thread strictly before it calls
// raft_start_key_rotation_poll(), which constructs the poll thread; the
// C++ memory model guarantees everything visible to the creating thread at
// that point is visible to the new thread once it starts, without any
// further synchronization.
unsigned int g_setup_key_version= ENCRYPTION_KEY_NOT_ENCRYPTED;
bool g_setup_encryption_enabled= false;

} // namespace

int raft_set_encryption_key(unsigned int key_id, unsigned int key_version)
{
  // SET_ENCRYPTION_KEY both registers the key material AND makes it the Raft
  // server's current key (the one new logfiles are encrypted under). So push
  // unconditionally: the same (key_id, key_version) may legitimately need to be
  // pushed more than once to (re-)assert it as current. For example, at startup
  // we seed every version the server's existing logfiles reference in no
  // particular order; pushing the actual current key afterwards must override
  // whichever was seeded last, even if that version was already seeded.
  // Callers that want to avoid a redundant push must track that themselves.
  return fetch_and_push_key(key_id, key_version) ? 0 : 1;
}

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
    if (!fetch_and_push_key(kv.first, kv.second))
    {
      raft::log_error() << "Failed to push requested key (" << kv.first << ", "
                        << kv.second << ") to Raft server";
      return false;
    }
  }

  // Cache encrypt_binlog so raft_start_key_rotation_poll() can read it
  // without pulling in <mysqld.h>. This governs only whether the poll thread
  // runs at all -- NOT whether the server is currently told to encrypt (that
  // is SET_ENCRYPTION_ENABLE, sent below and by the poll thread), since the
  // poll thread must keep running even while no usable key is available yet.
  raft_encryption_configured= (encrypt_binlog != 0);

  if (raft_encryption_configured)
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
      // sql/log.cc), so mirror it for the Raft logs: tell the server not to
      // encrypt new files rather than leave it with encryption enabled and no
      // current key. Unlike the binary log this is a one-time check, not a
      // per-file recheck; raft_start_key_rotation_poll() is what lets the
      // server pick up a key that becomes available later.
      raft::log_warn()
          << "encrypt_binlog is ON but the system data key is reported as "
             "not encrypted; Raft logs will not be encrypted until the key "
             "is updated";
      if (!push_encryption_enable(false))
      {
        raft::log_error()
            << "Failed to turn off Raft server log encryption";
        return false;
      }
    }
    // Push the current binlog master key last so it becomes the server's
    // current key, overriding whichever version the loop above seeded last
    // (SET_ENCRYPTION_KEY makes the pushed key current), then tell the server
    // to start encrypting new files under it.
    else if (raft_set_encryption_key(ENCRYPTION_KEY_SYSTEM_DATA, latest) != 0)
    {
      raft::log_error()
          << "encrypt_binlog is ON but the current binlog master key could "
             "not be pushed to the Raft server";
      return false;
    }
    else if (!push_encryption_enable(true))
    {
      raft::log_error()
          << "encrypt_binlog is ON but the Raft server could not be told to "
             "encrypt new logfiles";
      return false;
    }
    else
    {
      // Record exactly what was pushed so raft_start_key_rotation_poll()
      // seeds the poll thread from this, not from a fresh, possibly-racing
      // query of its own (see g_setup_key_version's comment above).
      g_setup_key_version= latest;
      g_setup_encryption_enabled= true;
    }
  }

  return true;
}

// ---- Runtime master-key rotation poll ----
//
// MariaDB has no key-rotation notification: the encryption plugin interface is
// pull-only (get_latest_key_version / get_key), and the key is rotated inside
// the key-management plugin with no callback to the server. So - like InnoDB's
// fil_crypt background threads - the Raft plugin polls the latest system-data
// key version and pushes an updated key to the Raft server when it changes.
// Unlike a binary-log hook this works even when log_bin is off, which matters
// because the Raft logs hold the data on disk regardless of the binary log.
//
// This poll is also what lets the Raft server start encrypting new logfiles
// after raft_setup_encryption_keys() found no usable key yet
// (ENCRYPTION_KEY_NOT_ENCRYPTED): the first time a valid version shows up, the
// poll pushes it and sends SET_ENCRYPTION_ENABLE(true). It deliberately does
// NOT handle the reverse transition (a previously-usable key later reporting
// ENCRYPTION_KEY_NOT_ENCRYPTED) by disabling encryption: unlike picking up a
// key, turning encryption off downgrades already-running logfiles to
// plaintext, which a background poll should not decide on its own on a
// signal that may be transient. It only warns; an operator who wants
// encryption genuinely off must change the configuration and restart.
namespace
{
std::thread g_key_poll_thread;
std::mutex g_key_poll_mutex;
std::condition_variable g_key_poll_cv;
bool g_key_poll_stop= false;

void key_rotation_poll_loop()
{
  my_thread_init();
  // Version this poll last pushed, so we only push on an actual rotation
  // rather than re-asserting the current key every cycle. Seeded from
  // g_setup_key_version -- what raft_setup_encryption_keys() actually pushed
  // -- rather than a fresh call to encryption_key_get_latest_version() here,
  // which could already reflect a rotation that happened after that push and
  // would then be silently (and wrongly) treated as already pushed. Once
  // seeded, this is thread-local (only this thread ever touches it), so no
  // further protection is needed.
  unsigned int last_pushed_version= g_setup_key_version;
  // Whether the Raft server has been told to encrypt new logfiles. Mirrors
  // g_setup_encryption_enabled for the same reason last_pushed_version
  // mirrors g_setup_key_version. Tracked separately from last_pushed_version
  // because a key push and the enable toggle can each fail independently and
  // must each be retried on their own until they succeed.
  bool currently_enabled= g_setup_encryption_enabled;
  std::unique_lock<std::mutex> lock(g_key_poll_mutex);
  while (!g_key_poll_stop)
  {
    // Re-read the interval each cycle so it can be tuned at runtime; clamp to
    // at least 1s so a mis-set 0 does not spin.
    const unsigned int interval=
        raft_key_rotation_check_interval ? raft_key_rotation_check_interval : 1;
    g_key_poll_cv.wait_for(lock, std::chrono::seconds(interval),
                           [] { return g_key_poll_stop; });
    if (g_key_poll_stop)
      break;
    // Poll and push outside the lock (the push does a synchronous round-trip to
    // the Raft server). Only push when the version actually changed.
    lock.unlock();
    const unsigned int latest=
        encryption_key_get_latest_version(ENCRYPTION_KEY_SYSTEM_DATA);
    if (latest != ENCRYPTION_KEY_VERSION_INVALID &&
        latest != ENCRYPTION_KEY_NOT_ENCRYPTED)
    {
      if (latest != last_pushed_version &&
          raft_set_encryption_key(ENCRYPTION_KEY_SYSTEM_DATA, latest) == 0)
        last_pushed_version= latest;
      // A key is usable now. If the server was not yet told to encrypt new
      // files (raft_setup_encryption_keys() found none at startup), tell it
      // now. Retried every cycle until it succeeds.
      if (!currently_enabled && push_encryption_enable(true))
        currently_enabled= true;
    }
    else if (latest == ENCRYPTION_KEY_NOT_ENCRYPTED && currently_enabled)
    {
      // The system data key was usable before and is now reported as not
      // encrypted -- e.g. a transient key-management plugin hiccup, or its
      // configuration was reloaded with this key id removed. Unlike picking
      // up a new key, turning encryption off is a security-relevant
      // downgrade with real consequences (already-running logfiles switch to
      // plaintext); a background poll should not make that call on a signal
      // that may well be transient. So this only warns and keeps encrypting
      // under the last-known-good key -- an operator who genuinely wants
      // encryption off must change the configuration and restart.
      raft::log_warn()
          << "The system data key is now reported as not encrypted after "
             "previously being usable; Raft logs will continue to be "
             "encrypted under the last known key. If this is intentional, "
             "disable encrypt_binlog and restart the server";
    }
    lock.lock();
  }
  my_thread_end();
}
} // namespace

bool raft_start_key_rotation_poll()
{
  // Only meaningful when the Raft server encrypts its logs (encrypt_binlog).
  // Deliberately independent of whether a usable key exists yet: the poll
  // must keep running while raft_setup_encryption_keys() left the server
  // disabled (ENCRYPTION_KEY_NOT_ENCRYPTED) so it can enable encryption once
  // a key becomes available.
  if (!raft_encryption_configured || g_key_poll_thread.joinable())
    return true;
  g_key_poll_stop= false;
  try
  {
    g_key_poll_thread= std::thread(key_rotation_poll_loop);
  }
  catch (const std::exception &e)
  {
    // std::thread's constructor throws std::system_error (e.g. EAGAIN under
    // thread/resource exhaustion) rather than returning an error code. Catch
    // it here instead of letting it propagate out of raft_init(), a plugin
    // callback the server does not expect to throw across.
    raft::log_error() << "Failed to start the Raft encryption key rotation "
                          "poll thread: " << e.what();
    return false;
  }
  return true;
}

void raft_stop_key_rotation_poll()
{
  if (!g_key_poll_thread.joinable())
    return;
  {
    std::lock_guard<std::mutex> lock(g_key_poll_mutex);
    g_key_poll_stop= true;
  }
  g_key_poll_cv.notify_all();
  g_key_poll_thread.join();
}
