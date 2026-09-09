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

#ifndef RAFT_ENCRYPTION_H
#define RAFT_ENCRYPTION_H

/**
 * After mariadb-raft-server has started, query it for the master keys
 * referenced by existing logfiles (GET_ENCRYPTION_KEYS), resolve each one
 * via the MariaDB encryption plugin, and push the resolved keys back
 * (SET_ENCRYPTION_KEY). If encrypt_binlog is ON and a usable system data key
 * is currently available, additionally push its latest version and send
 * SET_ENCRYPTION_ENABLE(true) so newly created logfiles are encrypted under
 * it; otherwise sends SET_ENCRYPTION_ENABLE(false) so new logfiles are
 * created in the clear until the key-rotation poll finds a usable key.
 *
 * Must be called after raft_server_start_process() and before BOOTSTRAP/START
 * is sent. See plugin/raft/DATA-AT-REST_ENCRYPTION.md (Sections 4.2 and 4.3).
 *
 * Returns true on success. A missing master key for an existing logfile is
 * not a failure (logged as a warning per design): the server is permissive
 * and will skip files it cannot open.
 */
bool raft_setup_encryption_keys();

/**
 * Push a single (possibly rotated) master key to the running Raft server.
 * Resolves the key bytes via the MariaDB encryption plugin and sends
 * SET_ENCRYPTION_KEY, which both registers the key material AND makes it the
 * server's current key. The push is unconditional: the same (key_id,
 * key_version) may be pushed more than once to (re-)assert it as current, so
 * callers that want to avoid a redundant round-trip must track that themselves
 * (the rotation poll only pushes when the latest version actually changes).
 * Called by the key rotation poll (below) and, at startup, by
 * raft_setup_encryption_keys().
 *
 * Returns 0 on success, non-zero if the key could not be resolved or pushed.
 */
int raft_set_encryption_key(unsigned int key_id, unsigned int key_version);

/**
 * Start / stop the background thread that polls for master-key rotation and
 * pushes an updated key to the Raft server, enabling encryption of new
 * logfiles (SET_ENCRYPTION_ENABLE(true)) the first time a usable key shows up
 * (see raft_encryption.cc). Start is a no-op unless encrypt_binlog is
 * enabled -- but runs regardless of whether a usable key is available yet, so
 * a key that starts out unavailable (ENCRYPTION_KEY_NOT_ENCRYPTED) can still
 * be picked up once it becomes usable. Both are safe to call once each and
 * idempotent. Start after raft_setup_encryption_keys(); stop before the Raft
 * server process is stopped.
 *
 * raft_start_key_rotation_poll() returns false if the poll thread could not
 * be created (std::thread's constructor throwing under e.g. resource
 * exhaustion is caught rather than left to propagate out of a plugin
 * callback); the caller must treat this as a fatal startup failure, the same
 * as a false return from raft_setup_encryption_keys().
 */
bool raft_start_key_rotation_poll();
void raft_stop_key_rotation_poll();

/**
 * True iff binlog encryption is configured ON at the MariaDB level
 * (encrypt_binlog != 0), regardless of whether a usable master key is
 * currently available. Set once by raft_setup_encryption_keys() and read by
 * raft_start_key_rotation_poll() to decide whether the poll thread should run
 * at all -- it must keep polling even while the key is temporarily
 * unavailable (ENCRYPTION_KEY_NOT_ENCRYPTED), so this is deliberately NOT the
 * same thing as "the Raft server is currently encrypting new files", which is
 * tracked server-side and toggled via SET_ENCRYPTION_ENABLE.
 */
extern bool raft_encryption_configured;

/**
 * Interval (seconds) at which the key-rotation poll checks for a new master-key
 * version. Backed by the raft_key_rotation_check_interval system variable
 * (defined in raft.cc).
 */
extern unsigned int raft_key_rotation_check_interval;

#endif // RAFT_ENCRYPTION_H
