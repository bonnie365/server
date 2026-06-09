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

/** @file certifier.hpp
 *
 * Interface definition for certifiers.
 */

#ifndef CRAFT_INCLUDE_CRAFT_CERTIFIER_HPP
#define CRAFT_INCLUDE_CRAFT_CERTIFIER_HPP

#include "buffer.hpp"
#include "types.hpp"

#include <functional>
#include <iosfwd>
#include <memory>

namespace craft {
class CcEvent;
class Id;
class RequestEvent;

class Certifier {
public:
  /**
   * Certification result enumeration.
   */
  enum result {
    /** Certification was success, total order sequence number
     * assigned. */
    success,
    /** Certification failed because of key conflict. */
    conflict,
    /** Write set was rejected for other reason. */
    reject,
    /** The request will be logged without certification. */
    skip,
    /** The request was not certified. */
    none
  };

  Certifier() { }
  virtual ~Certifier() = default;

  /**
   * Return the name of the certifier.
   */
  virtual const char* name() const = 0;
  /**
   * Callback type for synthetic events generated during certification.
   * The callback receives events that should be appended to the log
   * after the primary event being certified.
   */
  using SyntheticEventCallback =
    std::function<void(const std::shared_ptr<const RequestEvent>&)>;

  /**
   * Certify configuration change event with callback for synthetic events.
   *
   * When a configuration change removes clients that have pending NBO_END
   * obligations, synthetic NBO_END events are generated and passed to the
   * callback. The callback should append these events to the log after
   * the CcEvent.
   *
   * @param event Configuration change event to be certified.
   * @param callback Callback for synthetic events (may be called multiple
   *                 times).
   */
  virtual enum result certify(const std::shared_ptr<CcEvent>& event,
    const SyntheticEventCallback& callback)
    = 0;

  /**
   * Certify client request event.
   *
   * @param event Event corresponding to client request.
   */
  virtual enum result certify(const std::shared_ptr<RequestEvent>&) = 0;

  /**
   * Recover certifier to position indicated by log index.
   */
  virtual void recover(Index) = 0;

  /**
   * Get checkpoint buffer of the non-volatile state of the
   * certifier to be persisted in the log.
   */
  virtual Buffer checkpoint() const = 0;

private:
  Certifier(const Certifier&) = delete;
  Certifier& operator=(const Certifier&) = delete;
};

/** @todo Remove. */
typedef std::shared_ptr<Certifier> certifier_ptr;

std::ostream& operator<<(std::ostream& os, enum Certifier::result);
} // namespace craft

#endif // CRAFT_INCLUDE_CRAFT_CERTIFIER_HPP
