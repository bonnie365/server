/* Copyright 2022 Codership Oy <info@codership.com>

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301  USA */

#include "wsrep_raft_plugin.h"

#include <cstdlib>

#include <my_global.h>
#include <m_string.h>
#include <mysql/plugin_raft_replication.h>

#include "sql_plugin.h"

namespace
{

/**
  Static name of Raft replication plugin.
*/
LEX_CSTRING raft_replication_plugin_name= {
    STRING_WITH_LEN("raft")};

struct Wsrep_raft_plugin
{
  Wsrep_raft_plugin(THD *thd= nullptr) : m_thd{thd}
  {
    m_plugin= my_plugin_lock_by_name(m_thd, &raft_replication_plugin_name,
                                     MYSQL_REPLICATION_PLUGIN);
  }

  ~Wsrep_raft_plugin()
  {
    if (m_plugin)
    {
      plugin_unlock(m_thd, m_plugin);
    }
  }

  bool loaded() const { return m_plugin; }

  st_maria_plugin *decl() { return plugin_decl(m_plugin); }

private:
  THD *m_thd;
  plugin_ref m_plugin;
};

} // namespace

bool wsrep_is_raft_plugin_loaded()
{
  Wsrep_raft_plugin plugin;
  return plugin.loaded();
}

st_mysql_raft_replication *wsrep_get_raft_plugin_descriptor()
{
  Wsrep_raft_plugin plugin;
  return (st_mysql_raft_replication *) plugin.decl()->info;
}

const char *wsrep_get_raft_plugin_name()
{
  Wsrep_raft_plugin plugin;
  return plugin.decl()->name;
}

const char *wsrep_get_raft_plugin_author()
{
  Wsrep_raft_plugin plugin;
  return plugin.decl()->author;
}

const char *wsrep_get_raft_plugin_version_info()
{
  Wsrep_raft_plugin plugin;
  return plugin.decl()->version_info;
}
