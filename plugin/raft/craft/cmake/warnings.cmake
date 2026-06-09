#
# Copyright (C) 2025 MariaDB plc
#

include(CheckCXXCompilerFlag)

option(CRAFT_MAINTAINER_MODE
  "Enable extra warnings and convert all warnings to errors"
  OFF
  )

# Add warning into CMAKE_CXX_FLAGS without checking. This is useful for
# setting flags like -Werror which could cause a compiler error in
# check_cxx_compiler_flag().
macro(CRAFT_SET_CXX_FLAG warn)
  message(STATUS "Set compiler flag ${warn}")
  set(CMAKE_CXX_FLAGS "${warn} ${CMAKE_CXX_FLAGS}")
endmacro()

# Check if the warning is supported by the compiler and if it is,
# add to CMAKE_CXX_FLAGS. (Override possible -Werror to allow tests to succeed)
macro(CRAFT_CHECK_CXX_FLAG warn)
  check_cxx_compiler_flag("${warn} -Wno-error" CRAFT_HAVE_CXX_${warn})
  if (CRAFT_HAVE_CXX_${warn})
    set(CMAKE_CXX_FLAGS "${warn} ${CMAKE_CXX_FLAGS}")
  endif()
endmacro()

set(CRAFT_WARNING_FLAGS
  -Wall
  -Wcast-align
  -Wcast-function-type-strict
  -Wconversion
  -Wduplicated-branches
  -Wduplicated-cond
  -Wenum-compare
  -Wenum-conversion
  -Wextra
  -Wextra-semi
  -Wformat=2
  -Wformat-security
  -Winconsistent-missing-destructor-override
  -Wlogical-op
  -Wmisleading-indentation
  -Wmissing-braces
  -Wmissing-field-initializers
  -Wnon-virtual-dtor
  -Wnull-dereference
  -Wold-style-cast
  -Woverloaded-virtual
  -Wpedantic
  -Wself-assign
  -Wsign-conversion
  -Wsuggest-override
  -Wuninitialized
  -Wunused
  -Wuseless-cast
  -Wvla
  -Wwrite-strings
  -pedantic
  )
foreach(flag ${CRAFT_WARNING_FLAGS})
  craft_check_cxx_flag(${flag})
endforeach()

if (NOT CRAFT_MAINTAINER_MODE)
  return()
endif()
craft_set_cxx_flag(-Werror)
