#
#  Copyright (C) 2020 Codership Oy <info@codership.com>
#

# Coverage
# To produce a coverage report, configure with -DCRAFT_WITH_COVERAGE=ON, then:
#
#   cmake --build <build-dir>
#   ctest --test-dir <build-dir>
#   cmake --build <build-dir> --target coverage_report
#
# The HTML report is written to <build-dir>/coverage_report/index.html.
#
if (CRAFT_WITH_COVERAGE)
  # -fprofile-update=atomic avoids negative counts that geninfo (lcov 2.x)
  # rejects when the same TU is exercised by multiple threads.
  set(CMAKE_CXX_FLAGS
    "${CMAKE_CXX_FLAGS} -fprofile-arcs -ftest-coverage -fprofile-update=atomic")
  set(CMAKE_EXE_LINKER_FLAGS
    "${CMAKE_EXE_LINKER_FLAGS} -fprofile-arcs -ftest-coverage")

  set(_lcov_raw      "${CMAKE_BINARY_DIR}/lcov.info")
  set(_lcov_filtered "${CMAKE_BINARY_DIR}/lcov_filtered.info")
  set(_lcov_outdir   "${CMAKE_BINARY_DIR}/coverage_report")

  # lcov 2.x changed --no-external semantics so it would discard the
  # project's own sources in out-of-source builds. Capture everything and
  # exclude system headers and generated files in the build tree explicitly.
  add_custom_target(coverage_report
    COMMAND lcov --capture
            --directory "${CMAKE_BINARY_DIR}"
            --output-file "${_lcov_raw}"
            --ignore-errors mismatch,inconsistent,unused,gcov,source
    COMMAND lcov --remove "${_lcov_raw}"
            "/usr/*" "${CMAKE_BINARY_DIR}/*"
            --output-file "${_lcov_filtered}"
            --ignore-errors unused,inconsistent
    COMMAND genhtml --output-directory "${_lcov_outdir}"
            "${_lcov_filtered}"
            --ignore-errors source,inconsistent
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()
