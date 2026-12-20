#!/usr/bin/perl
# check_rockwheel_zip.pl <rockbox.zip>: the zip holds what the installers
# tell RockWheel from another Rockbox by, or this fails, and make zip with it
# (tools/root.make). The RockWheel app (RockWheel-Installer's
# core/src/state.rs, rockwheel_sign()) and install.sh and install.ps1 update
# a RockWheel iPod in place; another firmware's .rockbox they rename
# .rockbox-old-<date>, its settings and database with it. Without these a
# fresh install of the zip would look like another firmware's to them:
#
# - .rockbox/rockbox-info.txt says "Distribution: RockWheel" (tools/mkinfo.pl),
#   which the app after 1.1.0 and the scripts after 2.2.1 read;
# - the zips of the iPod Video, the classic and the photo, by that file's
#   Target, hold .rockbox/wps/iClassic-Square/About Backdrop.bmp
#   (tools/buildzip.pl), by which alone the app 1.1.0 and the scripts of
#   2.2.1 and before know RockWheel, for as long as the zips keep it.
#
# Core Perl only: the zip's central directory is read here, the info file
# inflated by IO::Uncompress::Unzip.

use strict;
use warnings;
use IO::Uncompress::Unzip qw(unzip $UnzipError);

my $INFO = ".rockbox/rockbox-info.txt";
my $DISTRIBUTION = "RockWheel";
my $MARKER = ".rockbox/wps/iClassic-Square/About Backdrop.bmp";
my %marked = map { $_ => 1 } qw(ipodvideo ipod6g ipodcolor);

my $zip = shift;
die "usage: check_rockwheel_zip.pl <rockbox.zip>\n" if !defined($zip) || @ARGV;

sub fail {
    print STDERR "check_rockwheel_zip.pl: $zip: $_[0]\n";
    exit 1;
}

# every member's uncompressed size, by its name, from the central directory
sub members {
    open(my $fh, '<:raw', $zip) or fail("can't read it: $!");
    my $size = -s $fh;
    my $tail = $size < 65557 ? $size : 65557; # the end record and a comment
    seek($fh, $size - $tail, 0) or fail("can't seek: $!");
    read($fh, my $end, $tail) == $tail or fail("can't read its end");
    my $at = rindex($end, "PK\x05\x06");
    fail("not a zip: no end of central directory") if $at < 0 || $at + 22 > $tail;
    my ($entries, $cd_size, $cd_offset) = unpack("x10 v V V", substr($end, $at, 22));
    fail("a zip64 archive, which this doesn't read")
        if $entries == 0xffff || $cd_offset == 0xffffffff;
    seek($fh, $cd_offset, 0) or fail("can't seek to its central directory");
    read($fh, my $cd, $cd_size) == $cd_size or fail("its central directory is cut short");
    close($fh);
    my %members;
    my $p = 0;
    for (1 .. $entries) {
        fail("its central directory is damaged")
            if $p + 46 > length($cd) || substr($cd, $p, 4) ne "PK\x01\x02";
        my ($usize, $nlen, $xlen, $clen) = unpack("x24 V v v v", substr($cd, $p, 46));
        $members{substr($cd, $p + 46, $nlen)} = $usize;
        $p += 46 + $nlen + $xlen + $clen;
    }
    return %members;
}

# the value of a "Key: value" line, the first of that key with a value, as
# the app reads it
sub value {
    my ($text, $key) = @_;
    for my $line (split /\r?\n/, $text) {
        next unless $line =~ /^\s*\Q$key\E\s*:\s*(.*?)\s*$/;
        return $1 if length($1);
    }
    return undef;
}

my %members = members();
$INFO = ".rockwheel/rockbox-info.txt" if exists $members{".rockwheel/rockbox-info.txt"};
fail("no $INFO") unless exists $members{$INFO};
my $info;
unzip($zip => \$info, Name => $INFO, BinModeOut => 1)
    or fail("can't read $INFO: $UnzipError");
my $distribution = value($info, "Distribution");
fail("$INFO doesn't say \"Distribution: $DISTRIBUTION\" (tools/mkinfo.pl)")
    unless defined($distribution) && $distribution eq $DISTRIBUTION;
my $target = value($info, "Target") // "";
if ($target eq "shanlingq2") {
    for my $file (qw(rockbox rockbox-info.txt q2app q2-rockwheel)) {
        fail("no .rockwheel/$file") unless $members{".rockwheel/$file"};
    }
}
if ($marked{$target}) {
    fail("no $MARKER, which the $target zip keeps (tools/buildzip.pl)")
        unless $members{$MARKER};
}
print "$zip: RockWheel's, by $INFO" .
      ($marked{$target} ? " and by $MARKER" : "") . " ($target)\n";
