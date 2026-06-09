/* Copyright 2025 Codership Oy <http://www.codership.com>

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

#include "raft_helpers.h"

#include "mraft_protocol.capnp.h"
#include "mraft/capnp_helpers.hpp"

#include <sstream>

craft::Id read_cluster_id(const craft::Buffer& cluster_meta)
{
  assert(!cluster_meta.empty());
  return mraft::read_helper<mraftp::ClusterMeta, craft::Id>(
    cluster_meta, [](auto& reader) {
      if (reader.hasClusterId()) {
        return craft::read_id(reader.getClusterId());
      }
      return craft::Id::nil();
    });
}

std::optional<craft::fs::path>
search_path(const std::string &executable_name)
{
  const char *path_env= std::getenv("PATH");
  if (!path_env)
  {
    return std::nullopt;
  }

  std::stringstream path_stream(path_env);
  std::string directory;
  while (std::getline(path_stream, directory, ':'))
  {
    if (directory.empty())
    {
      continue;
    }
    craft::fs::path full_path= craft::fs::path(directory) / executable_name;
    if (craft::fs::exists(full_path) &&
        craft::fs::is_regular_file(full_path) &&
        craft::fs::is_executable(craft::fs::status(full_path)))
    {
      return full_path;
    }
  }

  return std::nullopt;
}
