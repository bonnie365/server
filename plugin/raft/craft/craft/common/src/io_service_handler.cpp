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

#include "craft/io_service_handler.hpp"

#include "craft/capnp_helpers.hpp"

std::ostream& craft::operator<<(std::ostream& os, const Service& service)
{
  pretty_print_helper<craftp::Service>(
    os, [&service](auto& builder) { service.write_capnp(builder); });
  return os;
}

std::ostream& craft::operator<<(std::ostream& os, const ServiceList& services)
{
  pretty_print_helper<craftp::ServiceList>(
    os, [&services](auto& builder) { services.write_capnp(builder); });
  return os;
}

void craft::Service::write_capnp(craftp::Service::Builder& builder) const
{
  builder.setId(id_reader(id_));
  builder.setType(type_);
  auto address = builder.initAddress();
  address.setIp(address_.ip().to_string());
  address.setPort(address_.port());
  builder.setDistance(local_ ? 0 : 1);
  builder.setSegmentId(id_reader(segment_id_.as_id()));
}

void craft::Service::read_capnp(const craftp::Service::Reader& reader)
{
  id_ = read_id(reader.getId());
  type_ = reader.getType();
  auto address = reader.getAddress();
  address_ = { address.getIp(), address.getPort() };
  local_ = reader.getDistance() == 0 ? true : false;
  segment_id_ = SegmentId(read_id(reader.getSegmentId()));
}

void craft::ServiceList::write_capnp(craftp::ServiceList::Builder& root) const
{
  auto builder = root.initServices(static_cast<capnp::uint>(services_.size()));
  capnp::uint idx = 0;
  std::for_each(services_.begin(), services_.end(),
                [&idx, &builder](const auto& service) {
                  auto service_builder = builder[idx];
                  service.write_capnp(service_builder);
                  ++idx;
                });
}

void craft::ServiceList::read_capnp(const craftp::ServiceList::Reader& root)
{
  services_.clear();
  auto reader = root.getServices();
  for (auto service_reader : reader) {
      Service service;
      service.read_capnp(service_reader);
      services_.insert(service);
  }
}
