# Remove from the audit log $STRIP_LOG the queries of
# include/wait_until_count_sessions.inc, their number varies

--perl
my $f= $ENV{STRIP_LOG};
open(my $in, '<', $f) or die "open $f: $!";
my @lines= grep { !/"query":"(SHOW STATUS LIKE 'Threads_connected'|SELECT [0-9]+ <= [0-9]+)"/ } <$in>;
close($in);
open(my $out, '>', $f) or die "open $f: $!";
print $out @lines;
close($out);
EOF
