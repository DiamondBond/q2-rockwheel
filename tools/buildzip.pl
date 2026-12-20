#!/usr/bin/perl
#             __________               __   ___.
#   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
#   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
#   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
#   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
#                     \/            \/     \/    \/            \/
#

use strict;

use File::Copy; # For move() and copy()
use File::Find; # For find()
use File::Basename; # For basename()
use File::Path qw(mkpath rmtree); # For rmtree()
use Cwd;
use Cwd 'abs_path';
use Getopt::Long qw(:config pass_through);    # pass_through so not confused by -DTYPE_STUFF

my $ROOT="..";

my $ziptool;
my $output;
my $verbose;
my $install;
my $exe;
my $target;
my $modelname;
my $incfonts;
my $games;
my $target_id; # passed in, not currently used
my $rbdir; # can be non-.rockbox for special builds
my $app;
my $mklinks;

sub glob_mkdir {
    my ($dir) = @_;
    mkpath ($dir, $verbose, 0777);
    return 1;
}

sub glob_install {
    my ($_src, $dest, $opts) = @_;

    unless ($opts) {
        $opts = "-m 0664";
    }

    foreach my $src (glob($_src)) {
        unless ( -d $src || !(-e $src)) {
            system("install $opts \"$src\" \"$dest\"");
            print "install $opts \"$src\" -> \"$dest\"\n" if $verbose;
        }
    }
    return 1;
}

sub glob_copy {
    my ($pattern, $destination) = @_;
    print "glob_copy: $pattern -> $destination\n" if $verbose;
    foreach my $path (glob($pattern)) {
        copy($path, $destination);
    }
}

sub glob_move {
    my ($pattern, $destination) = @_;
    print "glob_move: $pattern -> $destination\n" if $verbose;
    foreach my $path (glob($pattern)) {
        move($path, $destination);
    }
}

sub glob_unlink {
    my ($pattern) = @_;
    print "glob_unlink: $pattern\n" if $verbose;
    foreach my $path (glob($pattern)) {
        unlink($path);
    }
}

sub find_copyfile {
    my ($pattern, $destination) = @_;
    print "find_copyfile: $pattern -> $destination\n" if $verbose;
    return sub {
        my $path = $_;
        my $source = getcwd();
        if ($path =~ $pattern && filesize($path) > 0 && !($path =~ /$rbdir/)) {
            if($mklinks) {
                print "link $path $destination\n" if $verbose;
                symlink($source.'/'.$path, $destination.'/'.$path);
            } else {
                print "cp $path $destination\n" if $verbose;
                copy($path, $destination);
                chmod(0755, $destination.'/'.$path);
            }
        }
    }
}

# A backdrop's name resolved as the firmware resolves it (path_append(), then the
# path walk): one that starts with "/" as it is, any other in $dir (without one, as
# for a .cfg's, the firmware opens nothing); "." dropped, ".." one up, at the root
# none. Its path in .rockbox, or undef.
sub theme_resolve {
    my ($name, $dir) = @_;
    if ($name !~ m{^/}) {
        return undef unless (defined($dir));
        $name = "$dir/$name";
    }
    my @parts;
    foreach my $part (split(m{/+}, $name)) {
        next if ($part eq '' || $part eq '.');
        if ($part eq '..') {
            pop(@parts);
        } else {
            push(@parts, $part);
        }
    }
    return undef unless (@parts > 1 && lc($parts[0]) eq '.rockbox');
    return join('/', @parts[1 .. $#parts]);
}

# The themes' backdrops, the pictures the firmware loads with backdrop_load(), which
# dithers them (FORMAT_DITHER): every picture in backdrops/, where ui_theme.c's looks
# take theirs from, a .cfg's "backdrop:", and what a skin names in %X, %XS or %XW
# (theme_resolve(), from the folder named as the skin). Nothing else of a theme is
# dithered, whatever its size, but a skin's images in a %VB viewport and icons, which
# no theme has. A picture is packaged one way, so one also used as a skin's image gets
# the backdrop's dither there too. Returns the set, by path in .rockbox in lower case
# as FAT matches a name, and each reference, which theme_install() checks.
sub theme_backdrops {
    my (%backdrops, @refs);
    foreach my $themedir (@_) {
        find({ no_chdir => 1, wanted => sub {
            return if (-d $File::Find::name);
            my $rel = substr($File::Find::name, length($themedir) + 1);
            $backdrops{lc($rel)} = 1 if ($rel =~ m{^backdrops/[^/]+\.bmp$}i);
            my $skin = ($rel =~ m{^(.+)\.(sbs|wps|fms)$}) ? $1 : undef;
            return unless ($skin || $rel =~ /\.cfg$/);
            open(my $in, '<', $File::Find::name) or die "can't read $File::Find::name";
            while (my $line = <$in>) {
                my @names;
                if ($skin) {
                    $line =~ s/(?<!%)#.*//s;
                    @names = grep { $_ ne '-' && $_ ne 'd' } ($line =~ /%X[SW]?\(([^)]+)\)/g);
                } elsif ($line =~ /^\s*backdrop:\s*(.*?)\s*$/i && $1 ne '' && $1 ne '-') {
                    @names = ($1);
                }
                foreach my $name (@names) {
                    my $path = theme_resolve($name, $skin ? "/.rockbox/$skin" : undef);
                    $backdrops{lc($path)} = 1 if (defined($path));
                    push(@refs, [$File::Find::name, $name, $path]);
                }
            }
            close($in);
        }}, $themedir);
    }
    return (\%backdrops, \@refs);
}

# A theme's 24 bit picture turned into what read_bmp_fd would make of it, so that it
# is only read at load time: 16 bit RGB565, top-down, dithered for a backdrop. Returns
# its width and height if it was turned.
sub theme_bmp_for_screen {
    my ($path, $dither) = @_;
    my @table = (0, 192, 48, 240, 12, 204, 60, 252, 3, 195, 51, 243, 15, 207, 63, 255);

    open(my $in, '<:raw', $path) or die "can't read $path";
    my $data = do { local $/; <$in> };
    close($in);

    my ($offset, $header, $w, $h, $planes, $bits, $compression) =
        unpack('L< L< l< l< S< S< L<', substr($data, 10, 28));
    return if ($bits != 24 || $compression != 0 || $h <= 0);

    my $stride = ($w * 3 + 3) & ~3;
    my $pixels = '';
    for (my $y = 0; $y < $h; $y++) {
        my $row = substr($data, $offset + ($h - 1 - $y) * $stride, $w * 3);
        my $dy = $dither ? ($table[$y & 15] & 0xAA) : 0;
        my @out;
        for (my $x = 0; $x < $w; $x++) {
            my ($b, $g, $r) = unpack('C3', substr($row, $x * 3, 3));
            my $delta = $dither ? ($table[$x & 15] ^ $dy) : 127;
            $r = (31 * $r + ($r >> 3) + $delta) >> 8;
            $g = (63 * $g + ($g >> 2) + $delta) >> 8;
            $b = (31 * $b + ($b >> 3) + $delta) >> 8;
            push(@out, ($r << 11) | ($g << 5) | $b);
        }
        $pixels .= pack('S<*', @out) . (($w & 1) ? "\0\0" : '');
    }

    my $start = 66;
    open(my $out, '>:raw', $path) or die "can't write $path";
    print $out pack('A2 L< S< S< L<', 'BM', $start + length($pixels), 0, 0, $start);
    print $out pack('L< l< l< S< S< L< L< l< l< L< L<',
                    40, $w, -$h, 1, 16, 3, length($pixels), 0, 0, 0, 0);
    print $out pack('L< L< L<', 0xF800, 0x07E0, 0x001F);
    print $out $pixels;
    close($out);
    return ($w, $h);
}

# The themes' folders copied into $temp_dir, their pictures packaged by
# theme_bmp_for_screen(), and a warning where a backdrop could be missed and shown
# undithered: a reference that names no packaged picture, and a 24 bit picture of the
# screen's size that no reference names.
sub theme_install {
    my ($temp_dir, $width, $height, $fonts_taken, @themedirs) = @_;
    my ($backdrops, $refs) = theme_backdrops(@themedirs);
    my %packaged;
    foreach my $themedir (@themedirs) {
        find({ no_chdir => 1, wanted => sub {
            return if ($File::Find::name eq $themedir);
            return if (%$fonts_taken && $File::Find::name =~ m{/([^/]+)\.fnt$}
                       && !$fonts_taken->{$1});
            my $rel = substr($File::Find::name, length($themedir) + 1);
            my $dest = "$temp_dir/$rel";
            if (-d $File::Find::name) {
                glob_mkdir($dest);
                return;
            }
            print "theme: $File::Find::name -> $dest\n" if $verbose;
            copy($File::Find::name, $dest);
            # a build in another folder (--rbdir): the themes' paths into it
            (my $rb = $rbdir) =~ s{^/}{};
            if ($rb ne ".rockbox" && $dest =~ /\.(cfg|sbs|wps|fms)$/i) {
                open(my $in, '<:raw', $dest) or die "can't read $dest";
                my $text = do { local $/; <$in> };
                close($in);
                $text =~ s{/\.rockbox/}{/$rb/}g;
                open(my $out, '>:raw', $dest) or die "can't write $dest";
                print $out $text;
                close($out);
            }
            return unless ($dest =~ /\.bmp$/i);
            $packaged{lc($rel)} = 1;
            my $dither = $backdrops->{lc($rel)};
            my ($w, $h) = theme_bmp_for_screen($dest, $dither);
            print STDERR "buildzip.pl: warning: $File::Find::name: a 24 bit picture of "
                . "the screen's size that no backdrop reference names, packaged undithered\n"
                if (!$dither && defined($w) && $w == $width && $h == $height);
        }}, $themedir);
    }
    foreach my $ref (@$refs) {
        my ($from, $name, $path) = @$ref;
        next if (defined($path) && ($packaged{lc($path)} || -f "$temp_dir/$path"));
        print STDERR "buildzip.pl: warning: $from: backdrop \"$name\" "
            . (defined($path) ? "matches no packaged picture\n" : "is not in .rockbox\n");
    }
}

sub find_installfile {
    my ($pattern, $destination) = @_;
    print "find_installfile: $pattern -> $destination\n" if $verbose;
    return sub {
        my $path = $_;
        if ($path =~ $pattern) {
        print "FIND_INSTALLFILE: $path\n";
            glob_install($path, $destination);
        }
    }
}


sub make_install {
    my ($src, $dest) = @_;

    my $bindir = $dest;
    my $libdir = $dest;
    my $userdir = $dest;

    my @plugins = ( "games", "apps", "demos", "viewers" );
    my @userstuff = ( "backdrops", "codepages", "docs", "fonts", "langs", "themes", "wps", "eqs", "icons" );
    my @files = ();

    if ($app) {
        $bindir .= "/bin";
        $libdir .= "/lib/rockbox";
        $userdir .= "/share/rockbox";
    } else {
        # for non-app builds we expect the prefix to be the dir above .rockbox
        $bindir .= "/$rbdir";
        $libdir = $userdir = $bindir;
    }
    if ($dest =~ /\/dev\/null/) {
        die "ERROR: No PREFIX given\n"
    }

    if ((!$app) && -e $bindir && -e $src && (abs_path($bindir) eq abs_path($src))) {
        return 1;
    }

    # binary
    unless ($exe eq "") {
        unless (glob_mkdir($bindir)) {
            return 0;
        }
        glob_install($exe, $bindir, "-m 0775");
    }

    # codecs
    unless (glob_mkdir("$libdir/codecs")) {
        return 0;
    }
    # Android has codecs installed as native libraries so they are not needed
    # in the zip.
    if ($modelname !~ /android/) {
        glob_install("$src/codecs/*", "$libdir/codecs", "-m 0755");
    }

    # plugins
    unless (glob_mkdir("$libdir/rocks")) {
        return 0;
    }
    foreach my $t (@plugins) {
        unless (glob_mkdir("$libdir/rocks/$t")) {
            return 0;
        }
        glob_install("$src/rocks/$t/*", "$libdir/rocks/$t", "-m 0755");
    }

    if(-e "$src/rocks/games/sgt_puzzles") {
        unless (glob_mkdir("$libdir/rocks/games/sgt_puzzles")) {
            return 0;
        }
        glob_install("$src/rocks/games/sgt_puzzles/*", "$libdir/rocks/games/sgt_puzzles", "-m 0755");
    }

    # rocks/viewers/lua
    unless (glob_mkdir("$libdir/rocks/viewers/lua")) {
        return 0;
    }
    glob_install("$src/rocks/viewers/lua/*", "$libdir/rocks/viewers/lua");

    #lua include scripts
    if(-e "$ROOT/apps/plugins/lua/include_lua") {
        unless (glob_mkdir("$libdir/rocks/viewers/lua")) {
            return 0;
        }
        glob_install("$ROOT/apps/plugins/lua/include_lua/*.lua", "$libdir/rocks/viewers/lua");
        #glob_mkdir("$temp_dir/rocks/viewers/lua");
        #glob_copy("$ROOT/apps/plugins/lua/include_lua/*.lua", "$temp_dir/rocks/viewers/lua/");
    }

    #lua example scripts
    if(-e "$ROOT/apps/plugins/lua_scripts") {
        unless (glob_mkdir("$libdir/rocks/demos/lua_scripts")) {
            return 0;
        }
        glob_install("$ROOT/apps/plugins/lua_scripts/*.lua", "$libdir/rocks/demos/lua_scripts");
        #glob_mkdir("$temp_dir/rocks/demos/lua_scripts");
        #glob_copy("$ROOT/apps/plugins/lua_scripts/*.lua", "$temp_dir/rocks/demos/lua_scripts/");
    }

    #lua picross puzzles
    if(-e "$ROOT/apps/plugins/picross") {
        unless (glob_mkdir("$libdir/rocks/games/.picross")) {
            return 0;
        }
        glob_install("$ROOT/apps/plugins/picross/*.picross", "$libdir/rocks/games/.picross");
    }

    # all the rest directories
    foreach my $t (@userstuff) {
        unless (glob_mkdir("$userdir/$t")) {
            return 0;
        }
        glob_install("$src/$t/*", "$userdir/$t");
    }

    # wps/ subfolders and bitmaps
    opendir(DIR, $src . "/wps");
    @files = readdir(DIR);
    closedir(DIR);

    foreach my $_dir (@files) {
        my $dir = "wps/" . $_dir;
        if ( -d "$src/$dir" && $_dir !~ /^\.\.?$/) {
            unless (glob_mkdir("$userdir/$dir")) {
                return 0;
            }
            glob_install("$src/$dir/*", "$userdir/$dir");
        }
    }

    # rest of the files, excluding the binary
    opendir(DIR,$src);
    @files = readdir(DIR);
    closedir(DIR);

    foreach my $file (grep (/[a-zA-Z]+\.(txt|config|ignore|sh)/,@files)) {
        glob_install("$src/$file", "$userdir/");
    }
    # Listening History's genre table, as the zip has it
    glob_install("$src/genre-table.dat", "$userdir/");
    return 1;
}

# Get options
GetOptions ( 'r|root=s'      => \$ROOT,
             'z|ziptool:s'   => \$ziptool,
             'm|modelname=s' => \$modelname,  # The model name as used in ARCHOS in the root makefile
             'i|id=s'        => \$target_id,  # The target id name as used in TARGET_ID in the root makefile
             'o|output:s'    => \$output,
             'f|fonts=s'     => \$incfonts,   # 0 - no fonts, 1 - fonts only 2 - fonts and package
             'g|games'       => \$games,      # RockWheel's second archive: the games of ROCKWHEEL_GAMES only
             'v|verbose'     => \$verbose,
             'install=s'     => \$install, # install destination
             'rbdir:s'       => \$rbdir, # If we want to put in a different directory
             'l|link'        => \$mklinks, # If we want to create links instead of copying files
             'a|app:s'       => \$app, # Is this an Application build?
    );

# GetOptions() doesn't remove the params from @ARGV if their value was ""
# Thus we use the ":" for those for which we use a default value in case of ""
# and assign the default value afterwards
if ($ziptool eq '') {
    $ziptool = "zip -r9 -X";
}
if ($output eq '') {
    $output = "rockbox.zip"
}
if ($rbdir eq '') {
    $rbdir = ".rockbox";
}

# Now @ARGV shuold be free of any left-overs GetOptions left
($target, $exe) = @ARGV;

my $firmdir="$ROOT/firmware";
my $appsdir="$ROOT/apps";
my $viewer_bmpdir="$ROOT/apps/plugins/bitmaps/viewer_defaults";

my $cppdef = $target;

sub gettargetinfo {
    open(GCC, ">gcctemp");
    # Get the LCD screen depth and graphical status
    print GCC <<STOP
\#include "config.h"
Bitmap: yes
Depth: LCD_DEPTH
LCD Width: LCD_WIDTH
LCD Height: LCD_HEIGHT
Icon Width: CONFIG_DEFAULT_ICON_WIDTH
Icon Height: CONFIG_DEFAULT_ICON_HEIGHT
#ifdef HAVE_REMOTE_LCD
Remote Depth: LCD_REMOTE_DEPTH
Remote Icon Width: CONFIG_REMOTE_DEFAULT_ICON_WIDTH
Remote Icon Height: CONFIG_REMOTE_DEFAULT_ICON_HEIGHT
#else
Remote Depth: 0
#endif
#ifdef HAVE_RECORDING
Recording: yes
#endif
STOP
;
    close(GCC);

    my $c="cat gcctemp | gcc $cppdef -I. -I$firmdir/export -E -P -";

    # print STDERR "CMD $c\n";

    open(TARGET, "$c|");

    my ($bitmap, $width, $height, $depth, $icon_h, $icon_w);
    my ($remote_depth, $remote_icon_h, $remote_icon_w);
    my ($recording);
    my $icon_count = 1;
    while(<TARGET>) {
        # print STDERR "DATA: $_";
        if($_ =~ /^Bitmap: (.*)/) {
            $bitmap = $1;
        }
        elsif($_ =~ /^Depth: (\d*)/) {
            $depth = $1;
        }
        elsif($_ =~ /^LCD Width: (\d*)/) {
            $width = $1;
        }
        elsif($_ =~ /^LCD Height: (\d*)/) {
            $height = $1;
        }
        elsif($_ =~ /^Icon Width: (\d*)/) {
            $icon_w = $1;
        }
        elsif($_ =~ /^Icon Height: (\d*)/) {
            $icon_h = $1;
        }
        elsif($_ =~ /^Remote Depth: (\d*)/) {
            $remote_depth = $1;
        }
        elsif($_ =~ /^Remote Icon Width: (\d*)/) {
            $remote_icon_w = $1;
        }
        elsif($_ =~ /^Remote Icon Height: (\d*)/) {
            $remote_icon_h = $1;
        }
        if($_ =~ /^Recording: (.*)/) {
            $recording = $1;
        }
    }
    close(TARGET);
    unlink("gcctemp");

    return ($bitmap, $depth, $width, $height, $icon_w, $icon_h, $recording,
            $remote_depth, $remote_icon_w, $remote_icon_h);
}

sub filesize {
    my ($filename)=@_;
    my ($dev,$ino,$mode,$nlink,$uid,$gid,$rdev,$size,
        $atime,$mtime,$ctime,$blksize,$blocks)
        = stat($filename);
    return $size;
}


sub buildzip {
    my ($image, $fonts)=@_;
    my $libdir = $install;
    my $temp_dir = ".rockbox";

    print "buildzip: image=$image fonts=$fonts\n" if $verbose;

    my ($bitmap, $depth, $width, $height, $icon_w, $icon_h, $recording,
        $remote_depth, $remote_icon_w, $remote_icon_h) =
      &gettargetinfo();

    # print "Bitmap: $bitmap\nDepth: $depth\n";

    # remove old traces
    rmtree($temp_dir);

    glob_mkdir($temp_dir);

    if(!$bitmap) {
        # always disable fonts on non-bitmap targets
        $fonts = 0;
    }
    if($fonts) {
        glob_mkdir("$temp_dir/fonts");
        chdir "$temp_dir/fonts";
        my $cmd = "$ROOT/tools/convbdf -f $ROOT/fonts/*bdf >/dev/null 2>&1";
        print($cmd."\n") if $verbose;
        system($cmd);
        copy("$ROOT/fonts/COPYING", "COPYING-fonts.txt");
        chdir("../../");

        if($fonts < 2) {
          # fonts-only package, return
          return;
        }
    }

    # create the file so the database indexer skips this folder
    open(IGNORE, ">$temp_dir/database.ignore")  || die "can't open database.ignore";
    close(IGNORE);
    # create the file so the talkclip generation skips this folder
    open(IGNORE, ">$temp_dir/talkclips.ignore")  || die "can't open talkclips.ignore";
    close(IGNORE);
    # create the file so bookmark generation skips this folder
    open(IGNORE, ">$temp_dir/bookmark.ignore")  || die "can't open bookmark.ignore";
    close(IGNORE);

    # the samsung ypr0 has a loader script that's needed in the zip
    if ($modelname =~ /samsungypr[01]/) {
        glob_copy("$ROOT/utils/ypr0tools/rockbox.sh", "$temp_dir/");
    }
    # add .nomedia on Android
    # in the zip.
    if ($modelname =~ /android/) {
        open(NOMEDIA, ">$temp_dir/.nomedia")  || die "can't open .nomedia";
        close(NOMEDIA);
    }
    # copy wifi firmware
    if ($modelname =~ /sansaconnect/) {
        glob_mkdir("$temp_dir/libertas");
        glob_copy("$ROOT/firmware/drivers/libertas/firmware/*", "$temp_dir/libertas/");
    }
    # add hbmenu shortcut's icon and 3dsx executable
    if ($modelname =~ /3ds/) {
        glob_copy("icon.icn", "$temp_dir/");
        glob_copy("rockbox.3dsx", "$temp_dir/");
    }
    # add prx executable
    if ($modelname =~ /psp/) {
        glob_copy("rockbox.prx", "$temp_dir/");
    }


    glob_mkdir("$temp_dir/langs");
    glob_mkdir("$temp_dir/rocks");
    glob_mkdir("$temp_dir/rocks/games");
    glob_mkdir("$temp_dir/rocks/apps");
    glob_mkdir("$temp_dir/rocks/demos");
    glob_mkdir("$temp_dir/rocks/viewers");

    if ($recording) {
        glob_mkdir("$temp_dir/recpresets");
    }

    glob_mkdir("$temp_dir/eqs");
    glob_copy("$ROOT/lib/rbcodec/dsp/eqs/*.cfg", "$temp_dir/eqs/"); # equalizer presets

    glob_mkdir("$temp_dir/wps");
    glob_mkdir("$temp_dir/icons");
    glob_mkdir("$temp_dir/themes");
    glob_mkdir("$temp_dir/codepages");

    if($bitmap) {
        system("$ROOT/tools/codepages");
    }
    else {
        system("$ROOT/tools/codepages -m");
    }

    glob_move('*.cp', "$temp_dir/codepages/");

    # Listening History's genre table, from the text one in the tree
    system("$ROOT/tools/genretable", "$ROOT/tools/genres/genre-table.txt",
           "$temp_dir/genre-table.dat") == 0
        or die "genretable failed\n";

    if($bitmap && $depth > 1) {
        glob_mkdir("$temp_dir/backdrops");
    }

    glob_mkdir("$temp_dir/codecs");

    # Android has codecs installed as native libraries so they are not needed
    # in the zip.
    if ($modelname !~ /android/) {
        find(find_copyfile(qr/.*\.codec/, abs_path("$temp_dir/codecs/")), 'lib/rbcodec/codecs');
    }

    # remove directory again if no codec was copied
    rmdir("$temp_dir/codecs");

    find(find_copyfile(qr/\.(rock|ovl|lua)/, abs_path("$temp_dir/rocks/")), 'apps/plugins');

    #lua include scripts
    if(-e "$ROOT/apps/plugins/lua/include_lua") {
        glob_mkdir("$temp_dir/rocks/viewers/lua");
        glob_copy("$ROOT/apps/plugins/lua/include_lua/*.lua", "$temp_dir/rocks/viewers/lua/");
    }

    #lua example scripts
    if(-e "$ROOT/apps/plugins/lua_scripts") {
        glob_mkdir("$temp_dir/rocks/demos/lua_scripts");
        glob_copy("$ROOT/apps/plugins/lua_scripts/*.lua", "$temp_dir/rocks/demos/lua_scripts/");
    }

    #lua picross puzzles
    if(-e "$ROOT/apps/plugins/picross") {
        glob_mkdir("$temp_dir/rocks/games/.picross");
        glob_copy("$ROOT/apps/plugins/picross/*.picross", "$temp_dir/rocks/games/.picross/");
    }

    # exclude entries for the image file types not supported by the imageviewer for the target.
    my $viewers = "$ROOT/apps/plugins/viewers.config";
    my $c="cat $viewers | gcc $cppdef -I. -I$firmdir/export -E -P -include config.h -";

    open VIEWERS, "$c|" or die "can't open viewers.config";
    my @viewers = <VIEWERS>;
    close VIEWERS;

    open VIEWERS, ">$temp_dir/viewers.config" or
        die "can't create $temp_dir/viewers.config";

    foreach my $line (@viewers) {
        if ($line =~ /([^,]*),([^,]*),/) {
            my ($ext, $plugin)=($1, $2);
            my $r = "${plugin}.rock";
            my $oname;

            my $dir = $r;
            my $name;

            # strip off the last slash and file name part
            $dir =~ s/(.*)\/(.*)/$1/;
            # store the file name part
            $name = $2;

            # get .ovl name (file part only)
            $oname = $name;
            $oname =~ s/\.rock$/.ovl/;

            # print STDERR "$ext $plugin $dir $name $r\n";

            if(-e "$temp_dir/rocks/$name") {
                if($dir ne "rocks") {
                    # target is not 'rocks' but the plugins are always in that
                    # dir at first!
                    move("$temp_dir/rocks/$name", "$temp_dir/rocks/$r");
                }
                print VIEWERS $line;
            }
            elsif(-e "$temp_dir/rocks/$r") {
                # in case the same plugin works for multiple extensions, it
                # was already moved to the viewers dir
                print VIEWERS $line;
            }

            if(-e "$temp_dir/rocks/$oname") {
                # if there's an "overlay" file for the .rock, move that as
                # well
                move("$temp_dir/rocks/$oname", "$temp_dir/rocks/$dir");
            }
        }
    }
    close VIEWERS;

    open CATEGORIES, "$ROOT/apps/plugins/CATEGORIES" or
        die "can't open CATEGORIES";
    my @rock_targetdirs = <CATEGORIES>;
    close CATEGORIES;
    foreach my $line (@rock_targetdirs) {
        if ($line =~ /([^,]*),(.*)/) {
            my ($plugin, $dir)=($1, $2);
            if($dir  eq 'games' and substr(${plugin}, 0, 4) eq "sgt-") {
                glob_mkdir("$temp_dir/rocks/$dir/sgt_puzzles");
                move("$temp_dir/rocks/${plugin}.rock", "$temp_dir/rocks/$dir/sgt_puzzles/${plugin}.rock");
            }
            else {
                move("$temp_dir/rocks/${plugin}.rock", "$temp_dir/rocks/$dir/${plugin}.rock");
            }
            if(-e "$temp_dir/rocks/${plugin}.ovl") {
                # if there's an "overlay" file for the .rock, move that as
                # well
                move("$temp_dir/rocks/${plugin}.ovl", "$temp_dir/rocks/$dir");
            }
            if(-e "$temp_dir/rocks/${plugin}.lua") {
                # if this is a lua script, move it to the appropriate dir
                move("$temp_dir/rocks/${plugin}.lua", "$temp_dir/rocks/$dir/");
            }
        }
    }

    glob_unlink("$temp_dir/rocks/*.lua"); # Clean up unwanted *.lua files (e.g. actions.lua, buttons.lua)

    copy("$ROOT/apps/tagnavi.config", "$temp_dir/");
    copy("$ROOT/apps/plugins/disktidy.config", "$temp_dir/rocks/apps/");

    if(-e "$temp_dir/rocks/viewers/open_plugins.rock") {
        my $cwd = getcwd();
        copy("$cwd/apps/plugins/open_plugins.opx", "$temp_dir/rocks/apps/open_plugins.opx") or
            print STDERR "Copy failed: $cwd/apps/plugins/open_plugins.opx $!\n";
    }

    if($bitmap) {
        copy("$ROOT/apps/plugins/sokoban.levels", "$temp_dir/rocks/games/sokoban.levels"); # sokoban levels
        copy("$ROOT/apps/plugins/snake2.levels", "$temp_dir/rocks/games/snake2.levels"); # snake2 levels
        copy("$ROOT/apps/plugins/rockbox-fonts.config", "$temp_dir/rocks/viewers/");
        # picross files
        copy("$ROOT/apps/plugins/picross_default.picross", "$temp_dir/rocks/games/picross_default.picross");
        copy("$ROOT/apps/plugins/bitmaps/native/picross_numbers.bmp",
             "$temp_dir/rocks/games/picross_numbers.bmp");
    }

    if(-e "$temp_dir/rocks/demos/pictureflow.rock") {
        copy("$ROOT/apps/plugins/bitmaps/native/pictureflow_emptyslide.136x136x16.bmp",
             "$temp_dir/rocks/demos/pictureflow_emptyslide.bmp");
        # Dieter's, its windows' grille, light and dark (make_dieter_theme.py);
        # not the Shanling Q2's, which has Classic alone
        if ($depth >= 16 && $modelname !~ /shanlingq2/) {
            copy("$ROOT/apps/plugins/bitmaps/native/pictureflow_emptyslide_dieter.136x136x16.bmp",
                 "$temp_dir/rocks/demos/pictureflow_emptyslide_dieter.bmp");
            copy("$ROOT/apps/plugins/bitmaps/native/pictureflow_emptyslide_dieter_dark.136x136x16.bmp",
                 "$temp_dir/rocks/demos/pictureflow_emptyslide_dieter_dark.bmp");
        }
        # an album whose cover isn't shown, as Missing Covers Caution has it
        copy("$ROOT/apps/plugins/bitmaps/native/pictureflow_unshownslide.136x136x16.bmp",
             "$temp_dir/rocks/demos/pictureflow_unshownslide.bmp");
        my ($pf_logo);
        if ($width < 200) {
            $pf_logo = "pictureflow_logo.100x18x16.bmp";
        } else {
            $pf_logo = "pictureflow_logo.193x34x16.bmp";
        }
        copy("$ROOT/apps/plugins/bitmaps/native/$pf_logo",
             "$temp_dir/rocks/demos/pictureflow_splash.bmp");

    }

    # RockWheel, the iPod Video, Photo, classic and Q2 builds: only the plugins
    # its menus open, with their data, and the viewers of those; or, for its
    # second archive, only Rockbox's games of ROCKWHEEL_GAMES
    if ($modelname =~ /\b(ipodvideo|ipodcolor|ipod6g|shanlingq2)\b/ && -e "$ROOT/apps/plugins/ROCKWHEEL") {
        my $list = sub {
            open my $fh, "$ROOT/apps/plugins/$_[0]" or die "can't open $_[0]";
            my @names = grep { /\S/ && !/^#/ } map { s/\s+//gr } <$fh>;
            close $fh;
            return @names;
        };
        my @core = $list->("ROCKWHEEL");
        my @extra = $list->("ROCKWHEEL_GAMES");
        my %in_core = map { $_ => 1 } @core;
        for my $g (@extra) {
            die "buildzip: $g is in both ROCKWHEEL and ROCKWHEEL_GAMES\n" if $in_core{$g};
        }
        # a game not in Extras > Games would be put on the iPod and never shown
        open my $menu, "$ROOT/apps/menus/extras_menu.c" or die "can't open extras_menu.c";
        my $extras = do { local $/; <$menu> };
        close $menu;
        for my $g (@extra) {
            die "buildzip: $g of ROCKWHEEL_GAMES isn't in apps/menus/extras_menu.c\n"
                if index($extras, "/$g.rock\"") < 0;
        }
        my %keep = map { $_ => 1 } ($games ? @extra : @core);
        my @gone;
        find({ no_chdir => 1, bydepth => 1, wanted => sub {
            my $f = $File::Find::name;
            if (-d $f) {
                rmdir($f) if ($f ne "$temp_dir/rocks"); # only when emptied
                return;
            }
            my $base = basename($f);
            my $stem = $base =~ s/\..*$//r;
            my $kept = grep { $stem eq $_ || index($stem, "${_}_") == 0 } keys %keep;
            unless ($kept) {
                unlink($f);
                push @gone, substr($f, length("$temp_dir/rocks/"));
            }
        }}, "$temp_dir/rocks");
        print "RockWheel: left out " . scalar(@gone) . " plugin files\n" if $verbose;

        open VIEWERS, "$temp_dir/viewers.config" or die "can't open viewers.config";
        my @lines = grep { /[^,]*,([^,]*),/ && -e "$temp_dir/rocks/$1.rock" } <VIEWERS>;
        close VIEWERS;
        open VIEWERS, ">$temp_dir/viewers.config" or die "can't write viewers.config";
        print VIEWERS @lines;
        close VIEWERS;
    }

    if($image) {
        # image is blank when this is a simulator
        if( filesize("rockbox.ucl") > 1000 ) {
            copy("rockbox.ucl", "$temp_dir/rockbox.ucl");  # UCL for flashing
        }
        if( filesize("rombox.ucl") > 1000) {
            copy("rombox.ucl", "$temp_dir/rombox.ucl");  # UCL for flashing
        }

        # Check for rombox.target
        if ($image=~/(.*)\.(\w+)$/)
        {
            my $romfile = "rombox.$2";
            if (filesize($romfile) > 1000)
            {
                copy($romfile, "$temp_dir/$romfile");
            }
        }
    }

    glob_mkdir("$temp_dir/docs");
    for(("COPYING",
         "LICENSES",
         "KNOWN_ISSUES"
        )) {
        copy("$ROOT/docs/$_", "$temp_dir/docs/$_.txt");
    }
    if ($fonts) {
        copy("$ROOT/docs/profontdoc.txt", "$temp_dir/docs/profontdoc.txt");
    }
    for(("sample.colours",
         "sample.icons"
        )) {
        copy("$ROOT/docs/$_", "$temp_dir/docs/$_");
    }

    # Now do the WPS dance
    if(-d "$ROOT/wps") {
        my $wps_build_cmd="perl $ROOT/wps/wpsbuild.pl ";
        $wps_build_cmd=$wps_build_cmd."-v " if $verbose;
        $wps_build_cmd=$wps_build_cmd." --tempdir=$temp_dir --rbdir=$rbdir -r $ROOT -m $modelname $ROOT/wps/WPSLIST $target";
        print "wpsbuild: $wps_build_cmd\n" if $verbose;
        system("$wps_build_cmd");
        print "wps_build_cmd: done\n" if $verbose;
    }
    else {
        print STDERR "No wps module present, can't do the WPS magic!\n";
    }

    # The theme's Helvetica has only Latin, so other scripts show as boxes.
    # Rockbox has no per-glyph fallback, so ship fonts to switch to: 18-Fixed
    # is the theme font's height, 16-GNU-Unifont covers nearly all of Unicode.
    if ($modelname =~ /shanlingq2/) {
        for (("18-Fixed", "16-GNU-Unifont")) {
            system("$ROOT/tools/convbdf -f -o \"$temp_dir/fonts/$_.fnt\" \"$ROOT/fonts/$_.bdf\" >/dev/null 2>&1");
        }
        # Q2 Pod's card-app files: Rockbox's row on Library's Apps, run in Q2 Pod's place
        copy("$ROOT/tools/shanlingq2/card/q2app", "$temp_dir/q2app");
        copy("$ROOT/tools/shanlingq2/card/q2-rockwheel", "$temp_dir/q2-rockwheel");
        chmod 0755, "$temp_dir/q2-rockwheel";
    }

    # until buildwps.pl is fixed, manually copy the classic_statusbar theme across
    mkdir "$temp_dir/wps/classic_statusbar", 0777;
    glob_copy("$ROOT/wps/classic_statusbar/*.bmp", "$temp_dir/wps/classic_statusbar");
    if ($depth >= 16 && $height > 480) {
        copy("$ROOT/wps/classic_statusbar.24.sbs", "$temp_dir/wps/classic_statusbar.sbs");
    } elsif ($depth == 16) {
        copy("$ROOT/wps/classic_statusbar.sbs", "$temp_dir/wps");
    } elsif ($depth > 1) {
        copy("$ROOT/wps/classic_statusbar.grey.sbs", "$temp_dir/wps/classic_statusbar.sbs");
    } else {
        copy("$ROOT/wps/classic_statusbar.mono.sbs", "$temp_dir/wps/classic_statusbar.sbs");
    }
    if ($remote_depth == $depth) {
        copy("$temp_dir/wps/classic_statusbar.sbs", "$temp_dir/wps/classic_statusbar.rsbs");
    } elsif ($remote_depth != 0) {
        copy("$ROOT/wps/classic_statusbar.mono.sbs", "$temp_dir/wps/classic_statusbar.rsbs");
    }

    # the stock iPod themes from themes/ and their fonts, made for 320x240;
    # for the iPod photo's 220x176 each theme's skins of that screen
    # (themes/<theme>/220x176/.rockbox, its own fonts' themes/fonts/220x176
    # too), and only the fonts those and apps/gui/ui_theme.c take there, of
    # the themes' fonts. Not iClassic Square's, which Classic had before it
    # took Classic (7G)'s look: themes/iClassic-Square stays, as the source
    # the other themes' tools read (themes/README.md). Of it only its About
    # Backdrop, .rockbox/wps/iClassic-Square/About Backdrop.bmp, RockWheel's
    # marker before rockbox-info.txt said "Distribution: RockWheel"
    # (tools/mkinfo.pl): the RockWheel app 1.1.0 and the install.sh and
    # install.ps1 of 2.2.1 and before tell RockWheel from another Rockbox by
    # that file alone, the later ones by either. Without it those offer a
    # first install, and the next one moves .rockbox aside as
    # .rockbox-old-<date>, settings and database with it. It is packaged as
    # 2.2.1 packaged it, dithered as the backdrop its skins named, so an
    # update writes the same bytes; no theme names iClassic Square's skins
    # (apps/gui/ui_theme.c). tools/check_rockwheel_zip.pl fails make zip on
    # a zip without it
    my @themedirs;
    my %fonts_taken;
    my $installed = sub { grep { !m{/themes/iClassic-Square/} } @_ };
    my $marker = "wps/iClassic-Square/About Backdrop.bmp";
    my $marker_from;
    if ($bitmap && $depth >= 16 && $width == 320 && $height == 240) {
        @themedirs = $installed->(glob("$ROOT/themes/*/.rockbox"));
        $marker_from = "$ROOT/themes/iClassic-Square/.rockbox";
    } elsif ($bitmap && $depth >= 16 && $width == 220 && $height == 176) {
        @themedirs = ($installed->(glob("$ROOT/themes/*/220x176/.rockbox")),
                      "$ROOT/themes/fonts/.rockbox");
        $marker_from = "$ROOT/themes/iClassic-Square/220x176/.rockbox";
        %fonts_taken = map { $_ => 1 } qw(12-Inter-SemiBold 14-Inter-Bold
            14-Inter-Medium 14-Inter-SemiBold 15-Inter-Medium 15-Inter-SemiBold
            17-Inter-Bold 53-Inter-Letters 16-GNU-Unifont
            64-Inter-Digits 25-Inter-Unit 38-Inter-Time
            19-RockWheel-Sans-Bold 36-RockWheel-Sans-Letters
            28-Inter-Bold-Lyrics);
        # The Q2 keeps iClassic Square's own skins and all the fonts.
    } elsif ($bitmap && $depth >= 16 && $width == 375 && $height == 320) {
        @themedirs = (glob("$ROOT/themes/*/375x320/.rockbox"),
                      "$ROOT/themes/fonts/.rockbox");
    }
    theme_install($temp_dir, $width, $height, \%fonts_taken, @themedirs);
    if (defined($marker_from)) {
        glob_mkdir("$temp_dir/wps/iClassic-Square");
        copy("$marker_from/$marker", "$temp_dir/$marker")
            or die "can't copy $marker_from/$marker: $!\n";
        theme_bmp_for_screen("$temp_dir/$marker", 1);
    }

    # and the info file
    copy("rockbox-info.txt", "$temp_dir/rockbox-info.txt");

    # copy the already built lng files
    glob_copy('apps/lang/*.lng', "$temp_dir/langs/");
    glob_copy('apps/lang/*.zip', "$temp_dir/langs/");
    # Copy over the Invalid Language fallback stuff
    glob_copy("$ROOT/apps/lang/Invalid*.talk", "$temp_dir/langs/");

    # Copy over any generated voice/talk clips
    glob_copy('Invalid*.talk', "$temp_dir/langs/");
    glob_copy('*.lng.talk', "$temp_dir/langs/");
    glob_copy('*.voice', "$temp_dir/langs/");

    # copy the .lua files, when Lua is there (RockWheel leaves it out)
    if (-e "$temp_dir/rocks/viewers/lua.rock") {
        glob_mkdir("$temp_dir/rocks/viewers/lua/");
        glob_copy('apps/plugins/lua/*.lua', "$temp_dir/rocks/viewers/lua/");
    }

    # finally, bundle map files for debug
    glob_mkdir("$temp_dir/debug");
    glob_copy("*.map", "$temp_dir/debug");

    # the second archive: the games' plugins and their data, to go beside the
    # first one's, and nothing else of the build
    if ($games) {
        opendir(my $dh, $temp_dir) or die "can't open $temp_dir";
        my @rest = grep { !/^\.\.?$/ && $_ ne "rocks" } readdir($dh);
        closedir($dh);
        rmtree("$temp_dir/$_") for @rest;
    }
# codecs and plugin maps add up
#    find(find_copyfile(qr/\.(map)/, abs_path("$temp_dir/debug")), 'lib');
#    find(find_copyfile(qr/\.(map)/, abs_path("$temp_dir/debug")), 'apps/plugins');
}

my ($sec,$min,$hour,$mday,$mon,$year,$wday,$yday,$isdst) =
 localtime(time);

$mon+=1;
$year+=1900;

#$date=sprintf("%04d%02d%02d", $year,$mon, $mday);
#$shortdate=sprintf("%02d%02d%02d", $year%100,$mon, $mday);

# made once for all targets
sub runone {
    my ($target, $fonts)=@_;

    # Strip the leading / from $rbdir unless we are installing an application
    # build - the layout is different (no .rockbox, but bin/lib/share)
    unless ($app && $install) {
        $rbdir = substr($rbdir, 1);
    }

    # build a full install .rockbox ($rbdir) directory
    buildzip($target, $fonts);

    unlink($output);

    if($fonts == 1 || $games) {
        # Don't include image file in fonts-only or games package
        undef $target;
    }
    if($target && ($target !~ /(mod|ajz|wma)\z/i)) {
        # On some targets, the image goes into .rockbox.
        copy("$target", ".rockbox/$target");
        undef $target;
    }

    if($install) {
        if($mklinks) {
            my $cwd = getcwd();
            symlink("$cwd/.rockbox", "$install/.rockbox");
            print "link .rockbox $install\n" if $verbose;
        } else {
            make_install(".rockbox", $install) or die "MKDIRFAILED\n";
            rmtree(".rockbox");
            print "rm .rockbox\n" if $verbose;
        }
    }
    else {
        unless (".rockbox" eq $rbdir) {
            mkpath($rbdir);
            rmtree($rbdir);
            move(".rockbox", $rbdir);
            print "mv .rockbox $rbdir\n" if $verbose;
        }

        # add hbmenu shortcut and cia file to zip file
        if ($modelname =~ /3ds/) {
            copy("rockbox.cia", "3ds");
            copy("$ROOT/packaging/3ds/rockbox.xml", "3ds");

            system("$ziptool -u $output 3ds/rockbox.xml $target >/dev/null");
            print "$ziptool $output $ROOT/packaging/3ds/rockbox.xml $target >/dev/null\n" if $verbose;
            system("$ziptool -u $output 3ds/rockbox.cia $target >/dev/null");
            print "$ziptool $output rockbox.cia $target >/dev/null\n" if $verbose;
        }

        # EBOOT.PBP file to zip file
        if ($modelname =~ /psp/) {
            mkpath("PSP/GAME/rockbox");
            copy("EBOOT.PBP", "PSP/GAME/rockbox");

            system("$ziptool -u $output PSP/GAME/rockbox/EBOOT.PBP $target >/dev/null");
            print "$ziptool $output EBOOT.PBP $target >/dev/null\n" if $verbose;
        }

        system("$ziptool $output $rbdir $target >/dev/null");
        print "$ziptool $output $rbdir $target >/dev/null\n" if $verbose;
        rmtree("$rbdir");
        print "rm $rbdir\n" if $verbose;
    }
};

if(!$exe) {
    # not specified, guess!
   if($target =~ /iriver/i) {
        $exe = "rockbox.iriver";
    }
}
elsif(($exe =~ /rockboxui/)) {
    # simulator, exclude the exe file
    $exe = "";
}
elsif($exe eq "librockbox.so") {
    # android, exclude the binary
    $exe="";
}

runone($exe, $incfonts);
