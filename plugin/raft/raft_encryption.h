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
 * (SET_ENCRYPTION_KEY). If encrypt_binlog is ON, additionally push the
 * latest version of the system data key so newly created logfiles are
 * encrypted under it.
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
 * True iff binlog encryption is enabled at the MariaDB level. Read once at
 * plugin init and exposed for raft_service.cc::make_start_params() so that
 * raft_lib does not need to include <mysqld.h>.
 */
extern bool raft_binlog_encryption_enabled;

#endif // RAFT_ENCRYPTION_H
