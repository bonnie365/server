# Merge Process for Raft Plugin/CRAFT

## Merge Upstream Raft Plugin

See `merge-upstream.sh`. Once the helper script is run, complete cherry-picks manually if there were any conflicts which need to be resolved or if commits were empty.

Record the commit hash of the last cherry-picked upstream commit
(see 'cherry picked from commit' comment in the last commit).

## Export Craft

Craft source code can be extracted with `extract-craft.sh` from

    git@github.com:mariadb-corporation/craft.git


## Post Processing

Test the changes. If there is need for bisecting, cherry-picked
commits will help.

Before GA, squash/rebase commits occasionally into single commit
to help with dealing with future rebases. The GA version should have
a single big patch implementing the base product, with additional
features and bugfixes cherry-picked.
