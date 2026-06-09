#!/bin/sh

# This file is free software; you can redistribute it and/or modify it
# under the terms of the GNU Lesser General Public License as published by
# the Free Software Foundation; either version 2.1 of the License, or
# (at your option) any later version.

if [ "${1}" = "-h" ] || [ "${1}" = "--help" ]; then
    cat <<EOF

Usage: ${0}

    The script mariadb-new-cluster is used to bootstrap new Raft Cluster,
    when all the nodes are down. Run mariadb_new_cluster on the first node only.
    On the remaining nodes simply run 'systemctl start @DAEMON_NAME@'.

    For more information on Raft Cluster configuration and usage see:
    https://mariadb.com/docs/release-notes/advanced-cluster/mariadb-advanced-cluster-quickstart-guide

EOF
    exit 0
fi

echo _WSREP_NEW_CLUSTER='--wsrep-new-cluster' > "@INSTALL_RUNDATADIR@/wsrep-new-cluster" && \
    systemctl restart mariadb.service

extcode=$?

rm -f "@INSTALL_RUNDATADIR@/wsrep-new-cluster"

exit $extcode
