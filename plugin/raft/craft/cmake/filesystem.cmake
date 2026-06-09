#
# Copyright (C) 2026 MariaDB plc
#
# Backend selection for craft/filesystem.hpp's C++17 <filesystem>
# compatibility layer (see craft::fs in that header).
#
# libstdc++ only ships <filesystem> starting with GCC 8. Detect whether
# the toolchain provides it and expose a single INTERFACE target,
# craft_filesystem, that carries the matching backend library and, when
# the fallback is used, the CRAFT_USE_EXPERIMENTAL_FILESYSTEM compile
# definition. Link craft_filesystem instead of spelling out the condition
# at each call site.
#

include(CheckIncludeFileCXX)
check_include_file_cxx("filesystem" CRAFT_HAVE_STD_FILESYSTEM)

add_library(craft_filesystem INTERFACE)
if (CRAFT_HAVE_STD_FILESYSTEM)
  # GCC 8 needs -lstdc++fs as a separate library for std::filesystem;
  # GCC 9+ folds it into the main libstdc++.
  if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND
      CMAKE_CXX_COMPILER_VERSION VERSION_LESS "9" AND
      CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL "8")
    target_link_libraries(craft_filesystem INTERFACE stdc++fs)
  endif()
else()
  # No C++17 <filesystem> (e.g. GCC 7.5.0, openSUSE Leap 15's default
  # compiler) -- craft/filesystem.hpp falls back to
  # std::experimental::filesystem from the Filesystem TS, which GCC
  # likewise provides in libstdc++fs.
  target_link_libraries(craft_filesystem INTERFACE stdc++fs)
  target_compile_definitions(craft_filesystem INTERFACE CRAFT_USE_EXPERIMENTAL_FILESYSTEM=1)
endif()
