# Developer Guide

## Build

Build requirements:
* Boost headers, minimum version 1.66
* Capnproto development libraries and tools
  ** On Debian based systems install libcapnp-dev, capnproto
  ** On RHEL based distributions, available from EPEL repository. Install
    capnproto-devel and capnproto
  ** If Capnproto cannot be found from the system, it will be downloaded
     and installed under the build directory

### Platform support and enabling the plugin

The enterprise build configuration (`cmake/build_configurations/enterprise.cmake`)
turns the plugin on by default with `SET(PLUGIN_RAFT DYNAMIC ...)`. `DYNAMIC`
(rather than `YES`) is deliberate: `YES` makes the plugin mandatory, so
`CONFIGURE_PLUGINS` aborts the build on any platform where the plugin produces
no target, while `DYNAMIC` means "build if possible, otherwise skip". The set of
platforms the plugin is *actually* built on is gated in `CMakeLists.txt`, which
is the single source of truth and applies uniformly to RPM, DEB and bintar
builds (all of which build natively on the target OS). A platform is supported
only if all of the following hold:

* OS is Linux
* Compiler is GCC, version 8 or newer
* The distribution is one of (detected from `/etc/os-release`):
  * RHEL / Rocky / Alma / CentOS / RedHat **9** or **10**
    (8 and older are excluded due to outdated OpenSSL and Boost)
  * **any** Ubuntu version
  * Debian **12** or **13** (11 and older are excluded)

On any other platform the plugin is silently skipped (`ADD_FEATURE_INFO(RAFT
"OFF" ...)`). The distribution gate keys off `/etc/os-release` rather than the
`RPM`/`DEB` CMake variables because the `DEB` variable only carries the vendor
(`Debian`/`Ubuntu`), not the version, and bintar builds pass neither variable.
If `/etc/os-release` cannot be read, the build falls back to matching the `RPM`
variable (e.g. `rhel9`, `rhel10`) for the RHEL family only.

To disable the plugin, pass `-DPLUGIN_RAFT=NO` on the CMake command line; an
explicit value takes precedence over the enterprise default. Passing
`-DPLUGIN_RAFT=YES` forces the plugin to be mandatory, which will *abort* the
build on an unsupported platform (the platform gate above runs first and leaves
no target for `CONFIGURE_PLUGINS` to find). Use `DYNAMIC` if you want
"build if possible" semantics on an arbitrary platform.

## Raft Server

Raft Plugin requires Raft Server to work. Raft Server is
distributed separately.

For building Raft Server packages, see `mariadb_raft/server/packaging/README.md`
in https://github.com/mariadb-corporation/craft.

Raft Server is managed by the Raft Plugin, there is no need to
set it up separately.

When fixing bugs in Raft Server, it is easist to use the external
Craft repository method outlined below. In that case the Raft Server
don't have to be installed in the system.

## Craft Library

The `craft` directory is exported from

  https://github.com/mariadb-corporation/craft

The changes in code under `craft` directory must not be committed directly.
The changes must go first in the Craft repository mentioned above, and the
`scripts/extract-craft.sh` must be used to bring in the changes for
commit.

If there is a need to work with Craft git repository,
the alternate location can be specified with
`-DRAFT_CRAFT=<path>` CMake option.

A build with `-DRAFT_CRAFT` does not support wolfSSL (`-DWITH_SSL=bundled`).
Use `-DWITH_SSL=system` instead. The external repository also builds
the Raft Server, which uses the system OpenSSL. The wolfSSL headers
given to the Raft Plugin then conflict with the OpenSSL headers.

## Testing

### MTR

All Galera/wsrep suites have a `combinations` file which contains configuration
for both the Galera Library (the `galera` combination) and the Raft Plugin (the
`raft` combination). Exactly one combination is run, selected from the
`WSREP_PROVIDER` environment variable:

* `WSREP_PROVIDER=raft` runs the `raft` combination.
* `WSREP_PROVIDER=<path>` (a Galera provider library) runs the `galera`
  combination.
* If `WSREP_PROVIDER` is not set, MTR tries to locate a Galera provider
  library (`/usr/lib*/galera*/libgalera_smm.so`). If one is found, the `galera`
  combination is run; otherwise the suite is skipped.

So `WSREP_PROVIDER` is not mandatory when a Galera library is installed
in a standard location, but it is required to run the `raft` combination.

There are two new MTR macros:
* `include/not_raft_plugin.inc` use this for tests which are specific
  to Galera library or otherwise cannot be run with Raft Plugin
* `include/have_raft_plugin.inc` use this for requiring Raft Plugin.

Raft Server is managed by the Raft Plugin, and all the necessary
configuration to run MTR is included in Raft/wsrep suite configuration
files.
