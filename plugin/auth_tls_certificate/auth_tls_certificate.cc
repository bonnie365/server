/* Copyright (C) 2026, MariaDB

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1335 USA */

#include <mysql/plugin_auth.h>

/* Defined in sql/sql_acl.cc*/
extern bool acl_user_has_require_subject(MYSQL_PLUGIN_VIO *vio);

/**
  Perform SSL/TLS certificate-based authentication.

  Rejects the connection when the account was not created with REQUIRE SUBJECT.
*/
static int ssl_auth(MYSQL_PLUGIN_VIO *vio, MYSQL_SERVER_AUTH_INFO *info)
{
  unsigned char *pkt;
  /* no user name yet ? read the client handshake packet with the user name */
  if (info->user_name == 0)
  {
    if (vio->read_packet(vio, &pkt) < 0)
      return CR_ERROR;
  }

  /* No password involved - suppress "Password used: YES/NO" in error msgs. */
  info->password_used= PASSWORD_USED_NO_MENTION;

  /*  Reject accounts that were not created with REQUIRE SUBJECT. */
  if (!acl_user_has_require_subject(vio))
    return CR_ERROR;

  return CR_OK;
}

static struct st_mysql_auth ssl_auth_handler=
{
  MYSQL_AUTHENTICATION_INTERFACE_VERSION,
  NULL,   /* client_auth_plugin: any standard client plugin is accepted */
  ssl_auth,
  NULL,   /* hash_password: NULL => skip password-validation plugins */
  NULL    /* preprocess_hash */
};

maria_declare_plugin(auth_tls_certificate)
{
  MYSQL_AUTHENTICATION_PLUGIN,
  &ssl_auth_handler,
  "tls_certificate",
  "MariaDB Corporation",
  "TLS certificate-based passwordless authentication",
  PLUGIN_LICENSE_GPL,
  NULL,   /* init */
  NULL,   /* deinit */
  0x0100,
  NULL,   /* status variables */
  NULL,   /* system variables */
  "1.0",
  MariaDB_PLUGIN_MATURITY_STABLE
}
maria_declare_plugin_end;
