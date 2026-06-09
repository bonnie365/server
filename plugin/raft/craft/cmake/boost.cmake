#
#  Copyright (C) 2020-2024 Codership Oy <info@codership.com>
#

set(Boost_USE_MULTITHREAD ON)
set(Boost_USE_STATIC_LIBS ON)
find_package(Boost 1.66 REQUIRED)

# This is to suppress deprecation message
#
#     The practice of declaring the Bind placeholders (_1, _2, ...)
#     in the global namespace is deprecated. Please use
#     <boost/bind/bind.hpp> + using namespace boost::placeholders,
#     or define BOOST_BIND_GLOBAL_PLACEHOLDERS to retain the current
#     behavior.
add_definitions(-DBOOST_BIND_GLOBAL_PLACEHOLDERS=1)
add_definitions(-DBOOST_ERROR_CODE_HEADER_ONLY=1)
option(CRAFT_DEBUG_BOOST_ASIO "Enable Boost::Asio debugging")
if (CRAFT_DEBUG_BOOST_ASIO)
  add_definitions(-DBOOST_ASIO_ENABLE_HANDLER_TRACKING)
endif()

# Add Boost include directory to the build
include_directories(SYSTEM ${Boost_INCLUDE_DIR})

# Suppress -Wnull-dereference for source files that transitively include
# <boost/asio.hpp> (or a Boost header that pulls it in).
#
# Boost.Asio 1.83 + GCC 13: -Wnull-dereference (a middle-end optimizer
# warning) fires on `a.target_ == b.target_` in
# boost/asio/io_context.hpp:994, reached via any_executor<>::equal_ex
# after -O2 inlines it from a template instantiated by user code.
# GCC's system-header suppression does not cover middle-end warnings
# emitted post-inlining, so under -Werror the false positive aborts
# every TU that transitively includes <boost/asio.hpp>. Drop the
# helper (and its call sites) once either GCC's null-deref analysis
# or Boost.Asio is fixed.
function(craft_boost_asio_suppress_null_dereference)
  set_source_files_properties(${ARGN}
    PROPERTIES COMPILE_FLAGS -Wno-null-dereference)
endfunction()
