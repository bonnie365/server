add_subdirectory(protocol)
add_library(craft_common_headers INTERFACE)
target_include_directories(craft_common_headers INTERFACE
                           ${CMAKE_CURRENT_SOURCE_DIR}/include)
# craft/address.hpp (a public header) uses craft::fs::... -- see
# cmake/boost.cmake -- so anyone including it, not just craft_common's own
# .cpp files, needs the matching CRAFT_USE_EXPERIMENTAL_FILESYSTEM compile
# definition and filesystem backend library.
target_link_libraries(craft_common_headers INTERFACE craft_filesystem)
add_subdirectory(src)
add_subdirectory(test)
