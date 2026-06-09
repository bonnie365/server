#!/usr/bin/env bash
set -eu

cd "$(dirname $0)/.."

CRAFT_COMMIT=${CRAFT_COMMIT:?"CRAFT_COMMIT is required"}

echo "Craft commit: ${CRAFT_COMMIT}"

CRAFT_REPO=${CRAFT_REPO:-"git@github.com:mariadb-corporation/craft.git"}

readonly ARCHIVE_FILES="CMakeLists.txt \
  cmake/ \
  craft/common \
  craft/common/CMakeLists.txt \
  craft/CMakeLists.txt \
  mariadb_raft/common \
  mariadb_raft/common/CMakeLists.txt \
  mariadb_raft/CMakeLists.txt \
  MARIADB_RAFT_VERSION"

rm -r craft || :
mkdir craft

# Check if CRAFT_REPO is a local path
if [[ "${CRAFT_REPO}" =~ ^(/|\./) ]] || [[ ! "${CRAFT_REPO}" =~ : ]]; then
    # Local repository - archive directly from local filesystem
    echo "Using local craft repository: ${CRAFT_REPO}"
    (cd "${CRAFT_REPO}" && \
        git archive ${CRAFT_COMMIT} ${ARCHIVE_FILES} \
        ) | (cd craft && tar xvf -)
else
    # Remote repository - use temporary clone
    echo "Using remote craft repository: ${CRAFT_REPO}"
    if ! [ -d craft.tmp ]
    then
        git clone ${CRAFT_REPO} craft.tmp
    fi

    (cd craft.tmp && git fetch origin && \
        git archive ${CRAFT_COMMIT} ${ARCHIVE_FILES} \
        ) | (cd craft && tar xvf -)
    rm -rf craft.tmp
fi

echo "${CRAFT_COMMIT}" > CRAFT_VERSION

git add craft
git add CRAFT_VERSION
echo "Review changes and commit"
