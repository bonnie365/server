package wsrep::common;

use base qw(Exporter);
our @EXPORT= qw(wsrep_not_ok wsrep_skip_combinations);

use File::Basename;
use Memoize;
memoize 'wrong_wsrep_version';
memoize 'check_garbd_support';
memoize 'check_wsrep_support';
memoize 'wsrep_not_ok';

use mtr_report;

my $extra_path;
my $mariabackup_path;
my $mariabackup_exe;
my $garbd_exe;
my $file_wsrep_provider;

sub wrong_wsrep_version() {
  my $check_version= dirname($My::SafeProcess::safe_process_cmd[0]) . '/wsrep_check_version';
  my $checked = `$check_version -p`;
  chomp($checked);
  return $? ? $checked : undef;
}

sub which($) { return `sh -c "command -v $_[0]"` }

sub check_garbd_support() {
  my $wsrep_path= dirname($file_wsrep_provider);
  $garbd_exe= ::mtr_file_exists($wsrep_path."/garb/garbd",
                                $wsrep_path."/../../bin/garb/garbd",
                                '/usr/bin/garbd');
  $ENV{MTR_GARBD_EXE}= $garbd_exe if $garbd_exe;
}

sub check_raft_sst_support() {
  my $which_sst= which("mariadb-raft-sst"); chomp($which_sst);
  $raft_sst_exe= ::mtr_file_exists(
      "$::bindir/plugin/raft/craft/mariadb_raft/server/src/mariadb-raft-sst",
      "$::path_client_bindir/mariadb-raft-sst",
      $which_sst,
      "/usr/bin/mariadb-raft-sst");
  if ($raft_sst_exe) {
    $ENV{MTR_RAFT_SST_EXE} = $raft_sst_exe;
    $ENV{PATH} = dirname($raft_sst_exe) . ":$ENV{PATH}";
    mtr_report(" - mariadb-raft-sst found: $raft_sst_exe");
  } else {
    mtr_error(" - mariadb-raft-sst not found");
  }
}

sub check_raft_server_support() {
  my $which_server= which("mariadb-raft-server"); chomp($which_server);
  $raft_server_exe= ::mtr_file_exists(
      "$::bindir/plugin/raft/craft/mariadb_raft/server/src/mariadb-raft-server",
      "$::path_client_bindir/mariadb-raft-server",
      $which_server,
      "/usr/bin/mariadb-raft-server");
  if ($raft_server_exe) {
    $ENV{MTR_RAFT_SERVER_EXE} = $raft_server_exe;
    $ENV{PATH} = dirname($raft_server_exe) . ":$ENV{PATH}";
    mtr_report(" - mariadb-raft-server found: $raft_server_exe");
    check_raft_sst_support();
  } elsif (defined $ENV{'WSREP_PROVIDER'} && $ENV{'WSREP_PROVIDER'} eq "raft") {
    mtr_error("WSREP_PROVIDER=raft is set but mariadb-raft-server was not found");
  } else {
    mtr_report(" - mariadb-raft-server not found, skipping Raft Plugin combinations");
  }
}

sub check_wsrep_support() {
  mtr_report(" - binaries built with wsrep patch");

  # ADD scripts to $PATH to that wsrep_sst_* can be found
  my ($spath) = grep { -f "$_/wsrep_sst_rsync"; } "$::bindir/scripts", $::path_client_bindir;
  mtr_error("No SST scripts") unless $spath;
  $ENV{PATH}="$spath:$ENV{PATH}";

  # ADD mariadb client to path so that wsrep_notify_cmd can find mariadb
  # client for loading the tables. (Don't assume each machine has mariadb installed)
  my ($cpath) = grep { -f "$_/mariadb"; } "$::bindir/scripts", $::path_client_bindir;
  mtr_error("No mariadb client found") unless $cpath;
  $ENV{PATH}="$cpath:$ENV{PATH}" unless $cpath eq $spath;

  # ADD my_print_defaults script path to path so that SST scripts can find it
  my $my_print_defaults_exe=
    ::mtr_exe_maybe_exists(
      "$::bindir/extra/my_print_defaults",
      "$::path_client_bindir/my_print_defaults");
  my $epath= "";
  if ($my_print_defaults_exe ne "") {
     $epath= dirname($my_print_defaults_exe);
  }
  mtr_error("No my_print_defaults") unless $epath;
  $ENV{PATH}="$epath:$ENV{PATH}" unless ($epath eq $spath) or
                                                 ($epath eq $cpath);

  $extra_path= $epath;

  if (which("socat")) {
    $ENV{MTR_GALERA_TFMT}="socat";
  } elsif (which("nc")) {
    $ENV{MTR_GALERA_TFMT}="nc";
  }

  $ENV{PATH}=dirname($ENV{XTRABACKUP}).":$ENV{PATH}" if $ENV{XTRABACKUP};

  # Check whether WSREP_PROVIDER environment variable is set.
  if (defined $ENV{'WSREP_PROVIDER'} && $ENV{'WSREP_PROVIDER'} eq "raft") {
    $file_wsrep_provider= "raft";
  } elsif (defined $ENV{'WSREP_PROVIDER'}) {
    $file_wsrep_provider= "";
    if ($ENV{'WSREP_PROVIDER'} ne "none") {
      if (::mtr_file_exists($ENV{'WSREP_PROVIDER'}) ne "") {
        $file_wsrep_provider= $ENV{'WSREP_PROVIDER'};
      } else {
        mtr_error("WSREP_PROVIDER env set to an invalid path");
      }
      check_garbd_support();
    }
    # WSREP_PROVIDER is valid; set to a valid path or "none").
    mtr_verbose("WSREP_PROVIDER env set to $ENV{'WSREP_PROVIDER'}");
  } else {
    # WSREP_PROVIDER env not defined. Lets try to locate the wsrep provider
    # library.
    $file_wsrep_provider=
      ::mtr_file_exists("/usr/lib64/galera-4/libgalera_smm.so",
                      "/usr/lib64/galera/libgalera_smm.so",
                      "/usr/lib/galera-4/libgalera_smm.so",
                      "/usr/lib/galera/libgalera_smm.so");
    if ($file_wsrep_provider ne "") {
      # wsrep provider library found !
      mtr_verbose("wsrep provider library found : $file_wsrep_provider");
      $ENV{'WSREP_PROVIDER'}= $file_wsrep_provider;
      check_garbd_support();
    } else {
      mtr_verbose("Could not find wsrep provider library, setting it to 'none'");
      $ENV{'WSREP_PROVIDER'}= "none";
    }
  }

  check_raft_server_support();
}

# Decide which entries of the 'combinations' file to skip so that exactly
# one provider combination is run, based on the selected WSREP_PROVIDER.
#
# By the time a suite's skip_combinations() runs, check_wsrep_support() has
# already resolved $ENV{'WSREP_PROVIDER'} to either "raft" or a galera
# provider library path (an explicitly set or auto-located library); the
# "none" case has caused wsrep_not_ok() to skip the suite altogether. So we
# run the 'raft' combination when WSREP_PROVIDER is "raft", and the 'galera'
# combination otherwise.
sub wsrep_skip_combinations() {
  if (defined $ENV{'WSREP_PROVIDER'} && $ENV{'WSREP_PROVIDER'} eq "raft") {
    return ['galera'];
  }
  return ['raft'];
}

sub wsrep_not_ok() {
  return "Not run for embedded server" if $::opt_embedded_server;
  return "WSREP is not compiled in" if not $::mysqld_variables{'wsrep-on'};
  check_wsrep_support();

  if ($file_wsrep_provider ne "raft") {
    return "No wsrep provider library" unless $file_wsrep_provider;
    return wrong_wsrep_version() if wrong_wsrep_version();
  }
  undef;
}

1;
