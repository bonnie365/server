/*
 * Copyright (C) 2025 MariaDB plc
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

#include "mraft/grastate.hpp"

#include "craft/buffer.hpp"
#include "craft/logger.hpp"

#include <boost/algorithm/string.hpp>

#include <cassert>
#include <sstream>
#include <vector>

static constexpr const char* NODE_ID_KEY = "node_id";
static constexpr const char* CLUSTER_ID_KEY = "cluster_id";
static constexpr const char* SAFE_TO_BOOTSTRAP_KEY = "safe_to_bootstrap";
static constexpr const char* LAST_EVENT_INDEX_KEY = "last_event_index";
static constexpr const char* SAFE_TO_RECOVER_KEY = "safe_to_recover";

template <class V>
static void write_key_val(std::ostream& os, const char* key, const V& val)
{
  os << key << ": " << val << "\n";
}

mraft::Grastate::Grastate(craft::PersistentStore &store) : m_store{store} {}

mraft::Grastate::~Grastate() {}

craft::Id mraft::Grastate::read_node_id() const
{
  read_file_if_needed();
  return m_node_id;
}


void mraft::Grastate::write_file()
{
  std::ostringstream os;
  write_key_val(os, CLUSTER_ID_KEY, m_cluster_id);
  write_key_val(os, NODE_ID_KEY, m_node_id);
  write_key_val(os, SAFE_TO_BOOTSTRAP_KEY, static_cast<int>(m_safe_to_bootstrap));
  write_key_val(os, LAST_EVENT_INDEX_KEY, m_last_event_index);
  write_key_val(os, SAFE_TO_RECOVER_KEY, static_cast<int>(m_safe_to_recover));
  const auto& str = os.str();
  craft::Buffer buf{str.data(), str.data() + str.size()};
  m_store.write(buf);
}

void mraft::Grastate::write(const craft::Id& node_id,
                         const craft::Id& cluster_id,
                         bool safe_to_bootstrap,
                         const craft::Index& last_event_index,
                         bool safe_to_recover)
{
  m_node_id = node_id;
  m_cluster_id = cluster_id;
  m_safe_to_bootstrap = safe_to_bootstrap;
  m_last_event_index = last_event_index;
  m_safe_to_recover = safe_to_recover;
  write_file();
}

craft::Id mraft::Grastate::read_cluster_id() const
{
  read_file_if_needed();
  return m_cluster_id;
}

bool mraft::Grastate::read_safe_to_bootstrap() const
{
  read_file_if_needed();
  return m_safe_to_bootstrap;
}

craft::Index mraft::Grastate::read_last_event_index() const
{
  read_file_if_needed();
  return m_last_event_index;
}

bool mraft::Grastate::read_safe_to_recover() const
{
  read_file_if_needed();
  return m_safe_to_recover;
}

void mraft::Grastate::warn_not_safe_to_bootstrap() const
{
  assert(!m_safe_to_bootstrap);
  craft::log_error() << "It may not be safe to bootstrap the cluster from this node. "
       << "It was not the last one to leave the cluster and may "
       << "not contain all the updates. To force cluster bootstrap "
       << "with this node, edit the " << m_store.filename() << " file manually and "
       << "set " << SAFE_TO_BOOTSTRAP_KEY << " to 1 .";
}

bool mraft::Grastate::exists() const
{
  return m_store.exists();
}

void mraft::Grastate::read_file_if_needed() const
{
  if (m_read)
  {
    return;
  }

  // Don't try to read again in case of error.
  m_read = true;
  if (!exists())
  {
    craft::log_warn() << "Could not open state file for reading: '"
                    << m_store.filename() << '\'';
    return;
  }

  auto buf = m_store.read();
  std::string str{buf.data(), buf.size()};
  std::istringstream is{str};
  std::string line;
  while (getline(is, line))
  {
    read_line(line);
  }
}

void mraft::Grastate::read_line(std::string line) const
{
  boost::trim(line);
  if (line.empty() || line[0] == '#')
  {
    return;
  }
  std::vector<std::string> vals;
  boost::split(vals, line, [](char c) { return c == ':';});

  if (vals.size() != 2) {
    craft::log_warn() << "Skipping grastate line '" << line << "'";
    return;
  }

  if (vals[0] == NODE_ID_KEY) {
    m_node_id = craft::Id{boost::trim_copy(vals[1])};
  }
  else if (vals[0] == CLUSTER_ID_KEY) {
    m_cluster_id = craft::Id{boost::trim_copy(vals[1])};
  } else if (vals[0] == SAFE_TO_BOOTSTRAP_KEY) {
    m_safe_to_bootstrap = std::stoi(boost::trim_copy(vals[1]));
  } else if (vals[0] == LAST_EVENT_INDEX_KEY) {
    m_last_event_index = craft::Index{std::stoi(boost::trim_copy(vals[1]))};
  } else if (vals[0] == SAFE_TO_RECOVER_KEY) {
    m_safe_to_recover = std::stoi(boost::trim_copy(vals[1]));
  } else {
    craft::log_warn() << "Unknown key-value pair: '" << line << "'";
  }
}
