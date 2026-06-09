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

#ifndef RAFT_HELPERS_H
#define RAFT_HELPERS_H

#include "craft/buffer.hpp"
#include "craft/filesystem.hpp"
#include "craft/id.hpp"

#include <optional>
#include <string>

/* Read cluster id from cluster metadata. */
craft::Id read_cluster_id(const craft::Buffer& cluster_meta);

/* Search for executable in PATH. */
std::optional<craft::fs::path>
search_path(const std::string &executable_name);

#endif /* RAFT_HELPERS_H */
