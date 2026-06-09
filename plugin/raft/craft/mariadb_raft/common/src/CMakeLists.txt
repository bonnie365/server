# Copyright (C) 2025 MariaDB Corp
#
# MariaDB Raft common components
#

add_library(mraft_common STATIC
            capnp_handlers.cpp
            cert_meta.cpp
            grastate.cpp
            state_id.cpp
            sst_protocol.cpp)
target_link_libraries(mraft_common PUBLIC
                      mraft_common_headers
                      mraft_protocol
                      craft_common)
