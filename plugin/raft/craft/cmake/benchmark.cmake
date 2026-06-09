#
#  Copyright (C) 2020 Codership Oy <info@codership.com>
#  Copyright (C) 2026 MariaDB plc
#

# Check if Google benchmark library is installed in the system
if (CRAFT_WITH_BENCHMARK)
    # First check if there's a local benchmark build in the workspace
    # Use BENCHMARK_DIR if provided (e.g., when building in worktrees),
    # otherwise use CMAKE_SOURCE_DIR
    if (NOT DEFINED BENCHMARK_DIR)
        set(BENCHMARK_DIR "${CMAKE_SOURCE_DIR}/benchmark")
    endif ()
    set(BENCHMARK_BUILD_DIR "${BENCHMARK_DIR}/build")

    if (EXISTS "${BENCHMARK_BUILD_DIR}")
        # Use locally built benchmark library
        message(STATUS "Using locally built benchmark from ${BENCHMARK_BUILD_DIR}")
        set(BENCHMARK_INCLUDE_DIR "${BENCHMARK_DIR}/include")
        set(BENCHMARK_LIBRARY_DIR "${BENCHMARK_BUILD_DIR}/src")
        set(BENCHMARK_FOUND TRUE)

        # Determine library type (static or shared)
        if (EXISTS "${BENCHMARK_LIBRARY_DIR}/libbenchmark.a")
            set(BENCHMARK_LIB_PATH "${BENCHMARK_LIBRARY_DIR}/libbenchmark.a")
            set(BENCHMARK_LIB_TYPE STATIC)
        elseif (EXISTS "${BENCHMARK_LIBRARY_DIR}/libbenchmark.so")
            set(BENCHMARK_LIB_PATH "${BENCHMARK_LIBRARY_DIR}/libbenchmark.so")
            set(BENCHMARK_LIB_TYPE SHARED)
        else ()
            message(FATAL_ERROR "Benchmark library not found in ${BENCHMARK_LIBRARY_DIR}. "
                "Please build it by running:\n"
                "  cd ${BENCHMARK_BUILD_DIR} && cmake --build . -j32")
        endif ()

        # Create imported target for the benchmark library
        add_library(benchmark_lib ${BENCHMARK_LIB_TYPE} IMPORTED)
        set_target_properties(
            benchmark_lib
            PROPERTIES
            IMPORTED_LOCATION "${BENCHMARK_LIB_PATH}"
            INTERFACE_INCLUDE_DIRECTORIES "${BENCHMARK_INCLUDE_DIR}"
        )

        # Create alias target to match benchmark::benchmark
        add_library(benchmark::benchmark ALIAS benchmark_lib)
    else ()
        # Fall back to system-installed benchmark
        find_package(benchmark REQUIRED)
    endif ()
endif ()
