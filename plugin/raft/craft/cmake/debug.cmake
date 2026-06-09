#
#  Copyright (C) 2025 Codership Oy <info@codership.com>
#

option(CRAFT_WITH_GLIBCXX_DEBUG "Enable GLIBCXX debugging" OFF)
if (CRAFT_WITH_GLIBCXX_DEBUG)
  add_compile_definitions(_GLIBCXX_DEBUG)
  add_compile_definitions(_GLIBCXX_ASSERTIONS)
endif()
