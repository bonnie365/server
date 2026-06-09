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

#ifndef CRAFT_MONOTONIC_INTEGER_HPP
#define CRAFT_MONOTONIC_INTEGER_HPP

#include <iosfwd> // std::ostream
#include <limits>
#include <string> // std::string, std::to_string

namespace craft {
/** class MonotonicInteger
 *
 * Class template for declaring type safe monotonic integers.
 */
template <typename T> class MonotonicInteger {
public:
  using native_type = T;

  /** Default constructor. Initializes to underlying type
   * default value. */
  MonotonicInteger()
    : value_ {}
  {
  }

  /** Construct from value of underlying type.     */
  MonotonicInteger(T value)
    : value_ { value }
  {
  }

  /** Copy constructor. */
  MonotonicInteger(const MonotonicInteger<T>&) = default;

  /** Assignment operator */
  MonotonicInteger<T>& operator=(const MonotonicInteger<T>&) = default;

  /** Assingn from value of underlying type. */
  MonotonicInteger<T>& operator=(T value)
  {
    value_ = value;
    return *this;
  }

  /** Get as underlying type. */
  T get() const { return value_; }

  /** Return minimum value.  */
  static MonotonicInteger<T> min() { return std::numeric_limits<T>::min(); }

  /** Return maximum value. */
  static MonotonicInteger<T> max() { return std::numeric_limits<T>::max(); }

private:
  template <typename U>
  friend MonotonicInteger<U>& operator++(MonotonicInteger<U>&);
  T value_;
};

template <typename T>
std::ostream& operator<<(std::ostream& os, MonotonicInteger<T> t)
{
  return (os << t.get());
}

template <typename T>
std::istream& operator>>(std::istream& is, MonotonicInteger<T>& t)
{
  T value;
  is >> value;
  t = value;
  return is;
}

template <typename T> MonotonicInteger<T>& operator++(MonotonicInteger<T>& t)
{
  ++t.value_;
  return t;
}

template <typename T, typename U>
MonotonicInteger<T> operator+(MonotonicInteger<T> left, U right)
{
  return left.get() + right;
}

template <typename T, typename U>
MonotonicInteger<T> operator-(MonotonicInteger<T> left, U right)
{
  return left.get() - right;
}

template <typename T>
bool operator==(MonotonicInteger<T> left, MonotonicInteger<T> right)
{
  return left.get() == right.get();
}

template <typename T, typename U>
bool operator==(MonotonicInteger<T> left, U right)
{
  return left == MonotonicInteger<T> { right };
}

template <typename T>
bool operator!=(MonotonicInteger<T> left, MonotonicInteger<T> right)
{
  return left.get() != right.get();
}

template <typename T, typename U>
bool operator!=(MonotonicInteger<T> left, U right)
{
  return left != MonotonicInteger<T> { right };
}

template <typename T>
bool operator<(MonotonicInteger<T> left, MonotonicInteger<T> right)
{
  return left.get() < right.get();
}

template <typename T>
bool operator<=(MonotonicInteger<T> left, MonotonicInteger<T> right)
{
  return left.get() <= right.get();
}

template <typename T>
bool operator>(MonotonicInteger<T> left, MonotonicInteger<T> right)
{
  return left.get() > right.get();
}

template <typename T, typename U>
bool operator>(MonotonicInteger<T> left, U right)
{
  return left > MonotonicInteger<T> { right };
}

template <typename T>
bool operator>=(MonotonicInteger<T> left, MonotonicInteger<T> right)
{
  return left.get() >= right.get();
}

template <typename T, typename U>
bool operator>=(MonotonicInteger<T> left, U right)
{
  return left >= MonotonicInteger<T> { right };
}

template <typename T> std::string to_string(MonotonicInteger<T> value)
{
  return std::to_string(value.get());
}
} // namespace craft

// Specialization to ensure that std::numeric_limits are not used
// with MonotonicIntegers.
#include <cassert>
namespace std {
template <typename T> class numeric_limits<craft::MonotonicInteger<T>> {
public:
  static craft::MonotonicInteger<T> min()
  {
    assert(!"Use craft::Index::min()");
    return craft::MonotonicInteger<T> { std::numeric_limits<T>::min() };
  }
  static craft::MonotonicInteger<T> max()
  {
    assert(!"Use craft::Index::max()");
    return craft::MonotonicInteger<T> { std::numeric_limits<T>::max() };
  }
  static constexpr int radix = std::numeric_limits<T>::radix;
  static constexpr int digits = std::numeric_limits<T>::digits;
  static constexpr int digits10 = std::numeric_limits<T>::digits10;
  static constexpr int max_digits10 = std::numeric_limits<T>::max_digits10;
  static constexpr bool is_specialized = false;
};
} // namespace std
#endif /* CRAFT_MONOTONIC_INTEGER_HPP */
