if (NOT BUILD_TESTING)
  return()
endif()
add_executable(grastate_test main.cpp grastate_test.cpp)
target_link_libraries(grastate_test mraft_common craft_unittest)
add_test(NAME grastate_test COMMAND grastate_test)

add_executable(cert_meta_test main.cpp cert_meta_test.cpp)
target_link_libraries(cert_meta_test mraft_common craft_unittest)
add_test(NAME cert_meta_test COMMAND cert_meta_test)

add_executable(app_meta_test main.cpp app_meta_test.cpp)
target_link_libraries(app_meta_test mraft_common craft_unittest)
add_test(NAME app_meta_test COMMAND app_meta_test)
