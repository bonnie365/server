#
# Copyright (C) 2022 Codership Oy <info@codership.com>
# Copyright (C) 2025 MariaDB Corp
#
# CapnProto library for serialization
#
# 1. Check if system wide CapnProto installation can be found. The
#    minimum version known to work is 0.7
# 2. If system wide installation is not available, download and install
#    CapnProto inside build directory.
#
set(CRAFT_CAPNP_VERSION 1.4.0)
set(CRAFT_CAPNP_URL
    https://github.com/capnproto/capnproto/archive/refs/tags/v${CRAFT_CAPNP_VERSION}.tar.gz)
set(CRAFT_CAPNP_HASH d14a9149b79c055fee9d5aa778defe8e8cee0d2a11f0729865cd30dcc345eef2)

# Whether this build ends up compiling CapnProto from the pinned upstream
# tarball rather than using the distro-provided package. Used by SBOM
# generation to decide whether CapnProto needs its own SBOM entry: a system
# package is already tracked by the OS vendor's SBOM/CVE feed, a bundled
# build downloaded from GitHub is not.
set(CRAFT_CAPNP_BUNDLED FALSE)

# CanpProto already configured elsewehere
if (TARGET CapnProto::capnp)
  message(STATUS "CapnProto already found")
  return()
endif()

option(CRAFT_CAPNP_STATIC "Build statically with CapnProto" OFF)
if (NOT CRAFT_CAPNP_STATIC)
  find_package(CapnProto 0.7 QUIET)
  if (CapnProto_FOUND)
    return()
  endif()
endif()

set(CRAFT_CAPNP_BUNDLED TRUE)

function(craft_capnp_install)
  message(STATUS "CapnProto not found from system, using ${CRAFT_CAPNP_URL}")

  set(CAPNP_DOWNLOAD_DIR ${CMAKE_CURRENT_BINARY_DIR}/capnproto)
  set(CAPNP_SOURCE_DIR ${CAPNP_DOWNLOAD_DIR}/src)
  set(CAPNP_BINARY_DIR ${CAPNP_DOWNLOAD_DIR}/build)
  set(CAPNP_INSTALL_DIR ${CAPNP_DOWNLOAD_DIR}/install)
  set(CAPNP_ARCHIVE ${CAPNP_DOWNLOAD_DIR}/capnproto.tar.gz)

  if(NOT EXISTS ${CAPNP_SOURCE_DIR}/CMakeLists.txt)
    message(STATUS "Downloading CapnProto")
    file(DOWNLOAD ${CRAFT_CAPNP_URL} ${CAPNP_ARCHIVE}
      SHOW_PROGRESS
      EXPECTED_HASH SHA256=${CRAFT_CAPNP_HASH})

    message(STATUS "Extracting CapnProto")
    execute_process(
      COMMAND ${CMAKE_COMMAND} -E tar xzf ${CAPNP_ARCHIVE}
      WORKING_DIRECTORY ${CAPNP_DOWNLOAD_DIR}
      RESULT_VARIABLE tar_result
      )
    if(NOT tar_result EQUAL 0)
      message(FATAL_ERROR "Failed to extract CapnProto archive.")
    endif()
    # Move files from versioned subdirectory to CAPNP_SOURCE_DIR
    file(RENAME
      ${CAPNP_DOWNLOAD_DIR}/capnproto-${CRAFT_CAPNP_VERSION}
      ${CAPNP_SOURCE_DIR})
  endif()

  message(STATUS "Configuring CapnProto")
  execute_process(
    COMMAND ${CMAKE_COMMAND} -B ${CAPNP_BINARY_DIR}
    -S ${CAPNP_SOURCE_DIR}
    # Forward the parent build's toolchain and flags so CapnProto is built
    # with the same C++ runtime (e.g. -stdlib=libc++) and sanitizer
    # instrumentation.
    -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
    -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
    -DCMAKE_C_FLAGS=${CMAKE_C_FLAGS}
    -DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}
    -DCMAKE_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_INSTALL_PREFIX=${CAPNP_INSTALL_DIR}
    -DCAPNP_LITE=OFF
    -DWITH_FIBERS=OFF
    -DWITH_OPENSSL=OFF
    -DWITH_ZLIB=OFF
    -DBUILD_TESTING=OFF
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    RESULT_VARIABLE capnp_config_result
    OUTPUT_VARIABLE capnp_config_output
    ERROR_VARIABLE capnp_config_error
    )
  if(NOT capnp_config_result EQUAL 0)
    message(FATAL_ERROR "Failed to configure CapnProto:\n${capnp_config_output}\n${capnp_config_error}")
  endif()

  message(STATUS "Compiling CapnProto")
  execute_process(
    COMMAND ${CMAKE_COMMAND} --build ${CAPNP_BINARY_DIR} -j4
    RESULT_VARIABLE capnp_build_result
    OUTPUT_VARIABLE capnp_build_output
    ERROR_VARIABLE capnp_build_error
    )
  if(NOT capnp_build_result EQUAL 0)
    message(FATAL_ERROR "Failed to build CapnProto:\n${capnp_build_output}\n${capnp_build_error}")
  endif()

  message(STATUS "Installing CapnProto to ${CAPNP_INSTALL_DIR}")
  execute_process(
    COMMAND ${CMAKE_COMMAND} -E env DESTDIR=${CAPNP_INSTALL_DIR} COMMAND ${CMAKE_COMMAND} --install ${CAPNP_BINARY_DIR}
    RESULT_VARIABLE capnp_install_result
    OUTPUT_VARIABLE capnp_install_output
    ERROR_VARIABLE capnp_install_error
    )
  if(NOT capnp_install_result EQUAL 0)
    message(FATAL_ERROR "Failed to install CapnProto:\n${capnp_install_output}\n${capnp_install_error}")
  endif()

  set(CapnProto_DIR "${CAPNP_INSTALL_DIR}/lib/cmake/CapnProto")
  if(NOT EXISTS "${CapnProto_DIR}")
    set(CapnProto_DIR "${CAPNP_INSTALL_DIR}/lib64/cmake/CapnProto")
  endif()

  if(NOT EXISTS "${CapnProto_DIR}")
    message(FATAL_ERROR "Could not find CapnProto cmake dir in ${CAPNP_INSTALL_DIR}")
  endif()

  set(CapnProto_DIR ${CapnProto_DIR} PARENT_SCOPE)
endfunction()
craft_capnp_install()

find_package(CapnProto ${CRAFT_CAPNP_VERSION} REQUIRED CONFIG)
