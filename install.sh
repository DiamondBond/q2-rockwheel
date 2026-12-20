#!/bin/bash
# Installs or updates RockWheel on an iPod Video (5th or 5.5th generation), an
# iPod photo or an iPod classic from a Mac or a Linux computer.
#
#   /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/ssarkisy/RockWheel/main/install.sh)"
#   /bin/bash -c "$(wget -qO- https://raw.githubusercontent.com/ssarkisy/RockWheel/main/install.sh)"
#
# Options, after a local download of this script:
#   --dry-run        look at the iPod and say what would be done, changing nothing
#   --from DIR       take the files from DIR instead of downloading them
#   --uninstall      remove the bootloader, so the iPod starts its stock firmware
#   --backup DIR     save the backup of the firmware partition, made before a
#                    bootloader is written or removed, in DIR (Video and photo)
#   --bootloader     (iPod classic) install RockWheel's bootloader again, as after
#                    an Update in Finder removed it
#   --folders        (Mac) put your playlist folders from Music on the iPod, for
#                    them to show there after the next sync
#   --games          add Rockbox's games to Extras > Games without asking
#   --games=sudoku,2048
#                    add only these of the games, by their files' names, and
#                    take the others off; each update keeps the same choice
#   --no-games       take those games off the iPod, and don't ask about them again
#
# It changes nothing without asking, unless all it has to do is update the firmware
# files, and the games if you added them. A Mac-formatted iPod has to be erased,
# and only after you type ERASE: on a Mac, and an iPod classic on Linux too.
# Before it writes or removes an iPod Video's or photo's bootloader, it saves the
# iPod's firmware partition on this computer, beside the RockWheel app's backups.

set -u

REPO="ssarkisy/RockWheel"
RELEASE_URL="https://github.com/$REPO/releases/latest/download"
# Each model's files in a release, and the bootloader this installer writes on
# it, by its SHA-256 (the app's table, core/src/bootloaders.rs, has the same).
# The Video: Rockbox's own bootloader, the one Rockbox Utility installs.
VIDEO_FILES="rockbox.zip bootloader-ipodvideo.ipod rockbox-games.zip"
VIDEO_BOOTLOADER_SHA256=19dfa0e930689f5afdeaae18f4c56b472cbed9c6c3a7039bb32b646d8040298f
# The photo: RockWheel's rw-bl2. Rockbox's v4.0 for it can't read a fragmented
# rockbox.ipod, so an iPod photo with v4.0 gets rw-bl2 in its place.
PHOTO_FILES="rockbox-ipodcolor.zip bootloader-ipodcolor.ipod rockbox-games-ipodcolor.zip"
PHOTO_BOOTLOADER_SHA256=ff9f7be5a7c85832443ef188e8655de82249c84bf9c1f1202f9bdc8b01f4e1cc
# What a bootloader on the photo is, by the SHA-256 of its bytes on the iPod:
# v4.0 is replaced; RockWheel's own and any other are kept
PHOTO_REPLACED=5c47d85d9d0346fcbb17ac2847ca5d97c1ef0cea055b6d1fd9778135be8aba6f
# The classic: its bootloader goes into the iPod's own memory through its update
# mode (DFU), as mks5lboot's images of the release's bootloader-ipod6g.ipod; the
# uninstall image holds no bootloader. By their SHA-256, as the app has them.
CLASSIC_FILES="rockbox-ipod6g.zip bootloader-ipod6g-install.dfu rockbox-games-ipod6g.zip"
CLASSIC_INSTALL_SHA256=3846fa79500b7bf97c494988cb7c1e5b5f1d1968b126c3d8bed69f8f18211bb2
CLASSIC_UNINSTALL=bootloader-ipod6g-uninstall.dfu
CLASSIC_UNINSTALL_SHA256=203e836412b71d3a16b3b57a5bf7ef034a0f5dcae1ca193685b8bfee33868a3a

DRY_RUN=0
UNINSTALL=0
REINSTALL=0
# what a classic's run that stops after its files says to finish it
RESUME=""
FOLDERS=0
# yes, no, some (the names in GAME_LIST), or empty: as the iPod has them
GAMES=""
GAME_LIST=""
# The games' folder on the iPod, and the extra games that releases had once
# and have no more, as "name:file,file" with their files in that folder: each
# run takes them off the iPod and out of the choice (the app's table,
# core/src/games.rs, has the same)
GAMES_DIR=.rockbox/rocks/games
FORMER_GAMES=""
FROM=""
# --backup's folder; the app's own folder for its backups otherwise (backups_dir)
BACKUP_DIR=""
WORK=""
DISK=""
# An iPod classic, and its music volume as rwclassic found it; its disk found
# and then ejected in this run, before the update mode
CLASSIC=0
CLASSIC_MOUNT=""
CLASSIC_SEEN=0
CLASSIC_LEFT=0
# find gave a mount the user can't write (C7 item 15)
CLASSIC_FOREIGN=0
# classic_fat_mount's try: "failed" when the FAT32 is there but couldn't be
# mounted for the user, "would" when a dry run stopped short of it
CLASSIC_MOUNT_TRY=""
# the last update mode's outcome; NO_RESUME after one a rerun can't mend
DFU_OUTCOME=""
NO_RESUME=0
# read_directory's error after a write (add_bootloader)
DIR_FAIL=""
# something was written to the iPod in this run, so that a stop no longer
# says "Nothing was changed." (nothing_changed)
CHANGED=0

say()  { printf '%s\n' "$*"; }
step() { printf '\n==> %s\n' "$*"; }
die()  { printf '\nError: %s\n' "$*" >&2; exit 1; }
# What a stop adds while this run has written nothing to the iPod: " Nothing
# was changed.", or unchanged's words once a classic's description went in
nothing_changed() { [ "$CHANGED" = 1 ] || printf ' %s' "$(unchanged "Nothing was changed.")"; }

# the classic's own temporary folder, kept apart from --from's
SCRATCH=""
# Linux: the script's own folder for the iPod's music volume, where mount(8)
# mounts it without udisks (user_mount_linux); let go of at exit
OWN_MOUNT=""
# backup_firmware's file while ipodpatcher fills it, removed if the run stops
PART=""

cleanup() {
    if [ -n "$WORK" ]; then rm -rf "$WORK"; fi
    if [ -n "$SCRATCH" ]; then rm -rf "$SCRATCH"; fi
    # the script's own mount of the iPod's music volume (user_mount_linux)
    if [ -n "$OWN_MOUNT" ]; then own_mount_gone; fi
    if [ -n "$PART" ]; then rm -f "$PART"; fi
}
trap cleanup EXIT

# Answers come from the terminal, also when this script itself came down a pipe
if ! { exec 3</dev/tty; } 2>/dev/null; then
    exec 3<&0
fi
ask() {
    printf '%s ' "$1"
    REPLY=""
    read -r REPLY <&3 || REPLY=""
}

confirm_erase() {
    ask "Type ERASE to erase this iPod, anything else to stop:"
    [ "$REPLY" = "ERASE" ] || die "Stopped. Nothing was changed."
}

# Whatever writes is skipped in a dry run, and says what it would have done
would() {
    if [ "$DRY_RUN" = 1 ]; then
        say "    Would $*"
        return 0
    fi
    return 1
}

# Run as /bin/bash -c "$(curl ...)" --games, bash takes the first word after the
# script for its $0: an option there is the first of the options
case "$0" in
    -*) set -- "$0" "$@" ;;
esac

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run)   DRY_RUN=1 ;;
        --uninstall) UNINSTALL=1 ;;
        --bootloader) REINSTALL=1 ;;
        --folders)   FOLDERS=1 ;;
        --games)     GAMES=yes ;;
        --no-games)  GAMES=no ;;
        --from)      shift; FROM="${1:-}"; [ -n "$FROM" ] || die "--from needs a folder" ;;
        --games=*)   GAMES=some; GAME_LIST=$(printf '%s' "${1#--games=}" | LC_ALL=C tr 'A-Z' 'a-z')
                     case "$GAME_LIST" in
                         *[!a-z0-9_,-]*|"") die "--games= takes the games' names with commas between them, as in --games=sudoku,2048" ;;
                     esac ;;
        --backup)    shift; BACKUP_DIR="${1:-}"; [ -n "$BACKUP_DIR" ] || die "--backup needs a folder"
                     case "$BACKUP_DIR" in /*) ;; *) BACKUP_DIR="$PWD/$BACKUP_DIR" ;; esac ;;
        -h|--help)   if [ -f "$0" ]; then sed -n '2,28p' "$0" | sed 's/^# \{0,1\}//'
                     else say "Options: --dry-run --folders --games --games=NAME,NAME --no-games --from DIR"
                          say "         --uninstall --backup DIR --bootloader"; fi
                     exit 0 ;;
        *)           die "Unknown option: $1" ;;
    esac
    shift
done
[ "$UNINSTALL" = 1 ] && [ "$REINSTALL" = 1 ] && die "--uninstall and --bootloader can't go together."

# OS: mac or linux; the steps that differ pick theirs by it (the Linux ones
# are after the Mac's, below)
case "$(uname -s)" in
    Darwin) OS=mac ;;
    MINGW*|MSYS*|CYGWIN*|Windows*)
        die "This installer is for macOS and Linux. On Windows, run this in PowerShell:
    irm https://raw.githubusercontent.com/$REPO/main/install.ps1 | iex" ;;
    *)  if grep -qi microsoft /proc/version 2>/dev/null; then
            die "This installer is for macOS and Linux. On Windows, run this in PowerShell, not in WSL:
    irm https://raw.githubusercontent.com/$REPO/main/install.ps1 | iex"
        fi
        [ "$(uname -s)" = Linux ] \
            || die "This installer is for macOS, Linux and Windows. The manual steps are in docs/advanced.md."
        OS=linux
        # ipodpatcher's build for this processor
        case "$(uname -m)" in
            x86_64|amd64)  ARCH=x86_64 ;;
            aarch64|arm64) ARCH=aarch64 ;;
            *) die "This installer runs on 64-bit Linux, on x86_64 or ARM (aarch64); this computer is $(uname -m). The manual steps are in docs/advanced.md." ;;
        esac ;;
esac

disk_value() {  # the value of a key in diskutil's description of a disk
    diskutil info -plist "$2" 2>/dev/null | plutil -extract "$1" raw -o - - 2>/dev/null
}

# The iPod's disk as it was found, to check it again before each write
# (same_ipod): a disk's name, disk4 or sdb, goes to the next disk that comes
# once the iPod is gone, and a download or a question can take minutes. On
# Linux, by the iPod's serial number and the disk's size; diskutil shows no
# serial, so on a Mac by the disk's own name for itself and its size.
DISK_ID=""
disk_id() {
    case $OS in
        mac)   printf '%s|%s\n' "$(disk_value MediaName "$DISK")" "$(disk_value TotalSize "$DISK")" ;;
        linux) lsblk -d -n -b -r -o SERIAL,SIZE "/dev/$DISK" 2>/dev/null | head -1 ;;
    esac
}

# The Video's and the photo's disk, just before a write, is still the iPod
# found at the start (the classic's path doesn't use it). A read that fails
# or differs is taken again a second later, as a disk can be slow to answer
# right after a write.
same_ipod() {
    local id what
    [ "$CLASSIC" = 1 ] && return 0
    [ -n "$DISK_ID" ] && [ "$(disk_id)" = "$DISK_ID" ] && return 0
    sleep 1
    id=$(disk_id)
    [ -n "$DISK_ID" ] && [ "$id" = "$DISK_ID" ] && return 0
    [ -n "$DISK_ID" ] || id=""
    case "$id" in
        ''|'|') case $OS in
                    mac)   what="name and size" ;;
                    linux) what="serial number and size" ;;
                esac
                what="Couldn't read the $what of /dev/$DISK, twice, to check that it is still the iPod found at the start: it may have been unplugged." ;;
        *)      what="/dev/$DISK isn't the iPod found at the start any more." ;;
    esac
    [ "$CHANGED" = 1 ] && die "$what Connect the iPod again and run this again to finish."
    die "$what Connect the iPod again and run this again. Nothing was changed."
}

find_ipod() {
    local found="" d name
    while :; do
        found=""
        for d in $(diskutil list external physical 2>/dev/null | sed -n 's#^/dev/\(disk[0-9]*\).*#\1#p'); do
            name=$(disk_value MediaName "$d")
            case "$name" in
                *[iI][pP][oO][dD]*) found="$found $d" ;;
            esac
        done
        set -- $found
        case $# in
            1) DISK=$1; DISK_ID=$(disk_id); return ;;
            0) say "No iPod found. Connect it with its cable. On the stock firmware it should"
               say "show up in Finder; if it doesn't, enable disk use for it in Finder first."
               ask "Press Return to look again, or type q to stop:"
               [ "$REPLY" = "q" ] && die "Stopped. Nothing was changed." ;;
            *) die "More than one iPod is connected. Leave only the one to install on." ;;
        esac
    done
}

# The checksum file `sums` has a line for `name`
listed() {  # <sums file> <name>
    awk -v n="$2" '$2 == n || $2 == "*" n { f = 1 } END { exit !f }' "$FILES/$1"
}

# The release's file into the files' folder: 0; 2 when the release hasn't it
# (404); 1 when the download itself failed
fetch() {  # <name>
    local code
    code=$(curl -sSL -o "$FILES/$1" -w '%{http_code}' "$RELEASE_URL/$1") && [ "$code" = 200 ] && return 0
    rm -f "${FILES:?}/${1:?}"
    [ "$code" = 404 ] && return 2
    return 1
}

# The release's (or --from's) file `name` is listed in the checksum file
# `sums`, and has that checksum
check_sum() {  # <sums file> <name>
    local want
    want=$(awk -v n="$2" '$2 == n || $2 == "*" n { print $1; exit }' "$FILES/$1")
    [ -n "$want" ] && [ "$(shasum -a 256 "$FILES/$2" | cut -d' ' -f1)" = "$want" ]
}

# A --from folder's file, by the folder's checksum file `sums` when it lists
# the file, as a release's files downloaded together do; a file the folder
# has no checksum for is taken as it is
from_sum() {  # <sums file> <name>
    [ -n "$FROM" ] && [ -f "$FILES/$1" ] && listed "$1" "$2" || return 0
    check_sum "$1" "$2" || die "$2 in $FROM doesn't match the folder's $1. Nothing was changed."
}

# ipodpatcher first, which reads the iPod's model: the rest of the files are
# that model's (fetch_model)
fetch_patcher() {
    step "Getting the files"
    if [ -n "$FROM" ]; then
        WORK=""
        FILES="$FROM"
    else
        WORK=$(mktemp -d "${TMPDIR:-/tmp}/rockwheel.XXXXXX") || die "Couldn't make a temporary folder."
        FILES="$WORK"
        local f
        for f in ipodpatcher SHA256SUMS; do
            say "    $f"
            curl -fsSL -o "$FILES/$f" "$RELEASE_URL/$f" || die "Couldn't download $f from $RELEASE_URL"
        done
        check_sum SHA256SUMS ipodpatcher || die "The download is damaged: its checksums don't match."
    fi
    [ -f "$FILES/ipodpatcher" ] || die "ipodpatcher is missing from $FILES"
    from_sum SHA256SUMS ipodpatcher
    chmod +x "$FILES/ipodpatcher"
    xattr -d com.apple.quarantine "$FILES/ipodpatcher" 2>/dev/null
    PATCHER="$FILES/ipodpatcher"
}

# The model's firmware, bootloader and games, each by its line in the
# checksum files: a release lists both models' files, and only this model's
# are downloaded. The games have a checksum file of their own, as SHA256SUMS
# has the files a script of 1.2 checks; a release without them is only asked
# nothing about them.
fetch_model() {
    local f
    # shellcheck disable=SC2086 # the three names, split on purpose
    set -- $MODEL_FILES
    FIRMWARE=$1 BOOTLOADER=$2 GAMES_ZIP=$3
    if [ -z "$FROM" ]; then
        step "Getting RockWheel for the $MODEL_NAME"
        for f in "$FIRMWARE" "$BOOTLOADER"; do
            listed SHA256SUMS "$f" \
                || die "$f isn't in this release's SHA256SUMS: this release may have no RockWheel for the $MODEL_NAME."
            say "    $f"
            fetch "$f"
            case $? in
                0) ;;
                2) die "Couldn't download $f from $RELEASE_URL: this release may have no RockWheel for the $MODEL_NAME." ;;
                *) die "Couldn't download $f from $RELEASE_URL" ;;
            esac
            check_sum SHA256SUMS "$f" || die "The download is damaged: its checksums don't match."
        done
        if curl -fsSL -o "$FILES/$GAMES_ZIP" "$RELEASE_URL/$GAMES_ZIP" 2>/dev/null \
            && curl -fsSL -o "$FILES/SHA256SUMS-games" "$RELEASE_URL/SHA256SUMS-games" 2>/dev/null; then
            say "    $GAMES_ZIP"
            check_sum SHA256SUMS-games "$GAMES_ZIP" || die "The download is damaged: its checksums don't match."
        else
            rm -f "${FILES:?}/${GAMES_ZIP:?}" "${FILES:?}/SHA256SUMS-games"
        fi
    fi
    for f in "$FIRMWARE" "$BOOTLOADER"; do
        [ -f "$FILES/$f" ] || die "$f is missing from $FILES"
        from_sum SHA256SUMS "$f"
    done
    [ -f "$FILES/$GAMES_ZIP" ] && from_sum SHA256SUMS-games "$GAMES_ZIP"
    [ "$(shasum -a 256 "$FILES/$BOOTLOADER" | cut -d' ' -f1)" = "$BOOTLOADER_SHA256" ] \
        || die "$BOOTLOADER isn't the bootloader this installer expects."
    # the firmware's own word on the player it is for
    unzip -p "$FILES/$FIRMWARE" .rockbox/rockbox-info.txt 2>/dev/null | grep -q "^Target: $TARGET\$" \
        || die "$FIRMWARE isn't RockWheel for the $MODEL_NAME."
}

read_ipod() {
    INFO=$(sudo "$PATCHER" "/dev/$DISK" --list 2>&1)
    MODEL=$(printf '%s\n' "$INFO" | sed -n 's/.*iPod model: \(.*\) ("[a-z]*pod").*/\1/p' | head -1)
    KIND=$(printf '%s\n' "$INFO" | sed -n 's/.*iPod model: .*("\([a-z]*pod\)").*/\1/p' | head -1)
    [ -n "$KIND" ] || { printf '%s\n' "$INFO" | tail -5 >&2; die "ipodpatcher doesn't recognise /dev/$DISK as an iPod."; }
    HAS_BOOTLOADER=0
    case "$INFO" in *"Third-party bootloader"*) HAS_BOOTLOADER=1 ;; esac
}

# What went wrong, as ipodpatcher said it: its [ERR] lines, or else its last ones
patcher_said() {  # <its output>
    printf '\n' >&2
    { printf '%s\n' "$1" | grep '^\[ERR\]' || printf '%s\n' "$1" | grep -v '^[[:space:]]*$' | tail -5; } \
        | sed 's/^/    /' >&2
}

# What ipodpatcher's model is to this installer: its files, its target, its name
choose_model() {
    case "$MODEL" in
        *Video*)       MODEL_NAME="iPod Video" TARGET=ipodvideo MODEL_FILES=$VIDEO_FILES
                       BOOTLOADER_SHA256=$VIDEO_BOOTLOADER_SHA256 BOOT_NAME="the Rockbox bootloader" ;;
        *Photo/Color*) MODEL_NAME="iPod photo" TARGET=ipodcolor MODEL_FILES=$PHOTO_FILES
                       BOOTLOADER_SHA256=$PHOTO_BOOTLOADER_SHA256 BOOT_NAME="RockWheel's bootloader" ;;
        *) die "This isn't an iPod Video, an iPod photo or an iPod classic, the models RockWheel supports." ;;
    esac
}

# Sectors of the iPod's disk, read as root, only read: <first byte> <bytes>,
# the first on a sector boundary; to stdout
read_disk() {
    sudo dd if="/dev/r$DISK" bs="$SECTOR" skip=$(( $1 / SECTOR )) count=$(( ($2 + SECTOR - 1) / SECTOR )) 2>/dev/null
}

# Little-endian and big-endian numbers in a file: <file> <offset>
# (od ends with an empty line, which NF leaves out)
le32() { od -An -tu1 -j "$2" -N4 "$1" | awk 'NF { print $1 + 256 * ($2 + 256 * ($3 + 256 * $4)); exit }'; }
be32() { od -An -tu1 -j "$2" -N4 "$1" | awk 'NF { print $4 + 256 * ($3 + 256 * ($2 + 256 * $1)); exit }'; }
# <file> <offset> <count>: those bytes as text, NULs left out (bash would warn)
bytes_at() { dd if="$1" bs=1 skip="$2" count="$3" 2>/dev/null | tr -d '\0'; }

# read_directory's stop: its own words, or DIR_FAIL's after a write
dir_die() { die "${DIR_FAIL:-$1}"; }

# The firmware partition's directory, as ipodpatcher reads it: its main
# firmware's version (Apple's, in its low byte) and the bootloader in it, by
# the SHA-256 of its bytes. Sets OSOS_VERS, and BOOT_SHA256 (empty: none).
read_directory() {
    local t fw=0 n i e dir x dev len entry at rd
    case $OS in
        mac)   SECTOR=$(disk_value DeviceBlockSize "$DISK") rd=read_disk ;;
        linux) SECTOR=$(sector_linux) rd=read_disk_linux ;;
    esac
    [ -n "$SECTOR" ] || dir_die "Couldn't read the iPod's sector size."
    t=$(mktemp -d "${TMPDIR:-/tmp}/rockwheel-dir.XXXXXX") || dir_die "Couldn't make a temporary folder."
    "$rd" 0 $((64 * SECTOR)) > "$t/head"
    if [ "$(od -An -tx1 -j 510 -N2 "$t/head" 2>/dev/null | tr -d ' ')" = 55aa ]; then
        fw=$(le32 "$t/head" $((0x1be + 8)))
    elif [ "$(bytes_at "$t/head" 0 2)" = ER ]; then
        # the Apple partition map's firmware partition (Apple_MDFW)
        n=$(be32 "$t/head" $((SECTOR + 4)))
        for ((i = 1; i <= n && i < 64; i++)); do
            e=$((i * SECTOR))
            if [ "$(bytes_at "$t/head" $((e + 48)) 11)" = Apple_MDFW ]; then
                fw=$(be32 "$t/head" $((e + 8)))
                break
            fi
        done
    fi
    if [ "${fw:-0}" -le 0 ]; then
        rm -rf "${t:?}"
        dir_die "Couldn't find the iPod's firmware partition."
    fi
    fw=$((fw * SECTOR))
    "$rd" "$fw" "$SECTOR" > "$t/fw"
    dir=$(( $(le32 "$t/fw" $((0x104))) + 0x200 ))
    x=$((dir % SECTOR))
    "$rd" $((fw + dir - x)) $((2 * SECTOR)) > "$t/dir"
    OSOS_VERS="" BOOT_SHA256=""
    for ((i = 0; i < 10; i++)); do
        e=$((x + 40 * i))
        [ "$(bytes_at "$t/dir" "$e" 4)" = '!ATA' ] || break
        [ "$(bytes_at "$t/dir" $((e + 4)) 4)" = soso ] || continue
        dev=$(le32 "$t/dir" $((e + 12)))
        len=$(le32 "$t/dir" $((e + 16)))
        entry=$(le32 "$t/dir" $((e + 24)))
        OSOS_VERS=$(le32 "$t/dir" $((e + 32)))
        if [ "$entry" -gt 0 ] && [ "$len" -gt "$entry" ]; then
            # an image's data is a sector past the partition's start
            at=$((fw + SECTOR + dev + entry))
            "$rd" $((at / SECTOR * SECTOR)) $((at % SECTOR + len - entry)) \
                | tail -c +$((at % SECTOR + 1)) | head -c $((len - entry)) > "$t/boot"
            # after a write, bytes that couldn't be read are a read that failed
            if [ -n "$DIR_FAIL" ] && [ "$(wc -c < "$t/boot")" -ne $((len - entry)) ]; then
                rm -rf "${t:?}"
                die "$DIR_FAIL"
            fi
            BOOT_SHA256=$(shasum -a 256 < "$t/boot" | cut -d' ' -f1)
        fi
        break
    done
    rm -rf "${t:?}"
    [ -n "$OSOS_VERS" ] || dir_die "Couldn't read the iPod's firmware directory."
}

# RockWheel's bootloader needs Apple's last firmware for the iPod: the Video's
# 1.3, the photo's 1.2.1 (on its 1.0 the bootloader hung on Apple's logo); in
# the main firmware's version, the low byte 0x12 and 0x13. Checked before a
# bootloader is written, not before an update of the files.
check_apple_firmware() {
    local low=$((OSOS_VERS & 0xff)) need has
    case "$TARGET" in
        ipodvideo) need=$((0x12)) has="1.3" ;;
        ipodcolor) need=$((0x13)) has="1.2.1" ;;
    esac
    [ "$low" -ge "$need" ] && return
    case "$TARGET/$low" in
        ipodcolor/0) low="1.0" ;;
        *) low=$(printf '0x%04x' "$OSOS_VERS") ;;
    esac
    case $OS in
        mac)   die "This iPod has Apple's software $low, and RockWheel needs $has. Select the iPod in Finder and click Update, not Restore: Update keeps your music. Then run this again. Nothing was changed." ;;
        linux) die "This iPod has Apple's software $low, and RockWheel needs $has. Update it with Finder on a Mac or iTunes on Windows (Update, not Restore: Update keeps your music), then run this again. Nothing was changed." ;;
    esac
}

convert_to_fat32() {
    step "Converting the iPod to FAT32"
    [ "$WRITE_BOOTLOADER" = 1 ] && backup_firmware
    would "write a new partition table to /dev/$DISK" && return
    same_ipod
    diskutil unmountDisk "/dev/$DISK" >/dev/null 2>&1 \
        || die "Couldn't unmount the iPod. Close Finder windows and apps using it, then run this again."
    CHANGED=1
    printf 'y\n' | sudo "$PATCHER" "/dev/$DISK" --convert >/dev/null 2>&1 \
        || die "Writing the partition table failed."
    # ipodpatcher answers 0 even when it wrote nothing, and a Mac-formatted
    # iPod has an s2 already, its firmware partition, which formatting would
    # wipe: the Mac has to see the new table, and the iPod be a "winpod"
    local i=0
    while { [ "$(disk_value Content "$DISK")" != "FDisk_partition_scheme" ] \
            || [ -z "$(disk_value DeviceNode "${DISK}s2")" ]; } && [ $i -lt 20 ]; do
        sleep 1; i=$((i + 1))
    done
    [ "$(disk_value Content "$DISK")" = "FDisk_partition_scheme" ] \
        && [ -n "$(disk_value DeviceNode "${DISK}s2")" ] \
        || die "The Mac hasn't seen the new partitions. Unplug the iPod, connect it again and run this again."
    read_ipod
    [ "$KIND" = "winpod" ] \
        || die "Converting failed: the iPod is still Mac-formatted. Nothing was formatted."
}

# Clusters of 32 KB, the first FAT and the clusters on 4 MiB boundaries (each FAT is
# a whole number of 2 MiB, so the second one starts on 2 MiB): flash cards write much
# faster like this, and a hard drive doesn't mind.
format_data() {
    local part="${DISK}s2" figures="${DISK}s2" block off size per4m reserved clusters fat fatunit cluster
    # a dry run on a Mac-formatted iPod sees its Apple map still: its HFS+
    # partition, s3, is the one the new table makes s2
    [ "$DRY_RUN" = 1 ] && [ "$KIND" = macpod ] && figures="${DISK}s3"
    block=$(disk_value DeviceBlockSize "$figures")
    off=$(disk_value PartitionMapPartitionOffset "$figures")
    size=$(disk_value TotalSize "$figures")
    if [ -z "$block" ] || [ -z "$off" ] || [ -z "$size" ]; then
        die "Couldn't read the size of /dev/$part."
    fi
    per4m=$((4194304 / block))
    off=$((off / block))
    reserved=$(( (per4m - off % per4m) % per4m ))
    while [ "$reserved" -lt 32 ]; do reserved=$((reserved + per4m)); done
    cluster=$((32768 / block))
    clusters=$((size / 32768 + 2))
    fat=$(( (clusters * 4 + block - 1) / block ))
    fatunit=$((per4m / 2))
    fat=$(( (fat + fatunit - 1) / fatunit * fatunit ))
    step "Formatting the music partition as FAT32"
    [ "$WRITE_BOOTLOADER" = 1 ] && backup_firmware
    would "run: newfs_msdos -F 32 -c $cluster -r $reserved -a $fat -v IPOD /dev/r$part" && return
    same_ipod
    diskutil unmountDisk "/dev/$DISK" >/dev/null 2>&1
    CHANGED=1
    sudo newfs_msdos -F 32 -c "$cluster" -r "$reserved" -a "$fat" -v IPOD "/dev/r$part" >/dev/null \
        || die "Formatting failed."
}

# The RockWheel app's folder for its backups of what a bootloader write
# changes, in its data folder: Tauri's app data folder for the release app's
# identifier, and the app's prepare.rs BACKUPS. The app reads only its own
# entries there, folders that have a backup.json.
APP_ID=io.github.ssarkisy.rockwheel-installer

# The user a run started with sudo is for (SUDO_UID): the backup's folders
# and file are made as them, so that nothing in their home folder becomes
# root's. Empty when run as the user, or as root itself (su -, a root login).
FOR_UID=""
if [ "$(id -u)" = 0 ]; then
    case "${SUDO_UID:-}" in ''|0|*[!0-9]*) ;; *) FOR_UID=$SUDO_UID ;; esac
fi

# A command as that user, or else as this one
as_user() {
    if [ -n "$FOR_UID" ]; then
        sudo -u "#$FOR_UID" "$@"
    else
        "$@"
    fi
}

# That user's home folder, from the user database: under sudo, HOME is
# root's on most Linux systems and the user's on a Mac
user_home() {
    case $OS in
        mac)   dscacheutil -q user -a uid "$FOR_UID" 2>/dev/null | sed -n 's/^dir: //p' | head -1 ;;
        linux) { getent passwd "$FOR_UID" 2>/dev/null \
                     || awk -F: -v u="$FOR_UID" '$3 == u' /etc/passwd 2>/dev/null; } | head -1 | cut -d: -f6 ;;
    esac
}

# Nothing when the home folder can't be found
backups_dir() {
    local home=~ xdg=${XDG_DATA_HOME:-}
    if [ -n "$FOR_UID" ]; then
        home=$(user_home)
        # root's own XDG_DATA_HOME isn't the user's
        case "$xdg" in "$home"/*) ;; *) xdg="" ;; esac
    fi
    case "$home" in /?*) ;; *) return 0 ;; esac
    case $OS in
        mac)   printf '%s\n' "$home/Library/Application Support/$APP_ID/bootloader-backups" ;;
        linux) case "$xdg" in
                   /*) printf '%s\n' "$xdg/$APP_ID/bootloader-backups" ;;
                   *)  printf '%s\n' "$home/.local/share/$APP_ID/bootloader-backups" ;;
               esac ;;
    esac
}

# The whole firmware partition, Apple's firmware and any bootloader in it,
# saved on this computer before ipodpatcher first writes or removes a
# bootloader in this run, with no question; a backup that fails stops the run
# before anything is written. ipodpatcher --write-partition puts it back.
BACKED_UP=0
backup_firmware() {
    local dir file part out
    [ "$BACKED_UP" = 1 ] && return 0
    dir=${BACKUP_DIR:-$(backups_dir)}
    [ -n "$dir" ] \
        || die "Couldn't find your home folder, for the backup of the firmware partition. To keep it elsewhere, run this again with --backup and a folder. Nothing was changed."
    file="$dir/$(date +%Y%m%d-%H%M%S)-$TARGET-firmware-partition.bin"
    part="$file.part"
    if would "back up the firmware partition to"; then
        say "    $file"
        BACKED_UP=1
        return 0
    fi
    same_ipod
    say "    Backing up the firmware partition to"
    say "    $file"
    # made by the user, so that the folders and the file are theirs, the file
    # with mode 600: ipodpatcher, as root, opens it with O_TRUNC, which keeps
    # both. It has its own name only once it has passed the checks below.
    as_user /bin/sh -c 'umask 077 && mkdir -p "$1" && [ ! -e "$2" ] && set -C && : > "$3"' \
            sh "$dir" "$file" "$part" 2>/dev/null \
        || die "Couldn't make the backup file in $dir. To keep it elsewhere, run this again with --backup and a folder. Nothing was changed."
    PART=$part
    # ipodpatcher answers 0 also when it couldn't read it (its main.c)
    if ! out=$(sudo "$PATCHER" "/dev/$DISK" --read-partition "$part" 2>&1) \
            || case "$out" in *"Partition extracted to"*) false ;; *) true ;; esac \
            || [ ! -s "$part" ]; then
        patcher_said "$out"
        rm -f "$part"
        PART=""
        die "Backing up the firmware partition failed. Nothing was changed."
    fi
    if ! as_user mv "$part" "$file" 2>/dev/null; then
        rm -f "$part"
        PART=""
        die "Couldn't name the backup file $file. Nothing was changed."
    fi
    PART=""
    BACKED_UP=1
    say "    To put it back, run the release's ipodpatcher with that file:"
    say "    sudo ./${PATCHER##*/} /dev/$DISK --write-partition <that file>"
}

add_bootloader() {
    local out
    step "Installing the bootloader"
    backup_firmware
    would "add $BOOT_NAME to the firmware partition, keeping the stock firmware" && return
    same_ipod
    case $OS in
        mac)   diskutil unmountDisk "/dev/$DISK" >/dev/null 2>&1 ;;
        linux) unmount_linux ;;
    esac
    # ipodpatcher answers 0 also when it couldn't write it
    CHANGED=1
    out=$(sudo "$PATCHER" "/dev/$DISK" --add-bootloader "$FILES/$BOOTLOADER" 2>&1) \
        || { patcher_said "$out"; die "Installing the bootloader failed."; }
    [ "$OS" = linux ] && settle_linux
    case "$out" in *"--add-bootloader failed"*) patcher_said "$out"; die "Installing the bootloader failed." ;; esac
    sudo "$PATCHER" "/dev/$DISK" --list 2>&1 | grep -q "Third-party bootloader" \
        || { patcher_said "$out"; die "The bootloader didn't end up on the iPod."; }
    # the one written, by its bytes on the iPod (the file less its 8-byte header)
    DIR_FAIL="The bootloader is on the iPod, but it couldn't be read back to check it. RockWheel's files aren't on the iPod yet: run the installer again to finish."
    read_directory
    DIR_FAIL=""
    [ "$BOOT_SHA256" = "$(tail -c +9 "$FILES/$BOOTLOADER" | shasum -a 256 | cut -d' ' -f1)" ] \
        || die "The bootloader on the iPod isn't the one written."
}

# RockWheel on the iPod, by what its firmware leaves in .rockbox: "info" when
# rockbox-info.txt says "Distribution: RockWheel", as every build of the
# firmware's since 3.0 writes it (its tools/mkinfo.pl); "marker" for the file
# every release before 3.0 has, and 3.0's zips keep (tools/buildzip.pl);
# "state" for neither but RockWheel's own files, which plain Rockbox never
# writes: its health log, written at every USB connection since 1.4.0
# (apps/health_log.c), or the ids of the songs of the last sync, written by
# every sync's import since 1.3.0 (apps/itunesdb.h). Nothing for another
# firmware's .rockbox, or none. The app and install.ps1 have the same rule
# (RockWheel-Installer's core/src/state.rs, rockwheel_sign()): the first
# Distribution line with a value counts, as the app reads it.
rockwheel_sign() {  # <mount>
    local r="$1/.rockbox"
    if [ -f "$r/rockbox-info.txt" ] && head -c 65536 "$r/rockbox-info.txt" 2>/dev/null \
            | awk -F: '{ k = $1; gsub(/^[ \t]+|[ \t\r]+$/, "", k) }
                       k == "Distribution" { v = substr($0, index($0, ":") + 1)
                                             gsub(/^[ \t]+|[ \t\r]+$/, "", v)
                                             if (v == "") next; found = v == "RockWheel"; exit }
                       END { exit !found }'; then
        echo info
    elif [ -f "$r/wps/iClassic-Square/About Backdrop.bmp" ]; then
        echo marker
    elif [ -f "$r/health.log" ] || [ -f "$r/itunesdb_ids.dat" ]; then
        echo state
    fi
}

# What a stop says the run changed: on a classic in Apple's disk mode,
# put_description writes the iPod's own description before the question and
# the room check that can still stop the run
DESCRIPTION_PUT=0
unchanged() {  # <the sentence for nothing changed>
    if [ "$DESCRIPTION_PUT" = 1 ]; then
        say "Only the iPod's own description (iPod_Control/Device/SysInfoExtended) was written; nothing else was changed."
    else
        say "$1"
    fi
}

# Another firmware's .rockbox is renamed, so that its settings and database
# don't meet RockWheel's, never on a guess: only once the person says yes.
# ASIDE is 1 then, and OLD the name it gets; in a dry run, 1 once it says it
# would ask. A RockWheel known only by its own files is updated in place, and
# the run says so. A volume formatted by this run has no .rockbox.
ASIDE=0
OLD=""
decide_aside() {  # <mount>
    local sign
    [ "$FRESH" = 1 ] && return 0
    [ -d "$1/.rockbox" ] || return 0
    sign=$(rockwheel_sign "$1")
    case "$sign" in
        info|marker) return 0 ;;
        state) say ""
               say "    RockWheel's own files are in .rockbox, but not the file that marks it as"
               say "    RockWheel's: it is updated in place."
               return 0 ;;
    esac
    if [ "$DRY_RUN" = 1 ]; then
        say "    Would ask whether to rename the .rockbox folder, which isn't RockWheel's, to"
        say "    .rockbox-old-<date>."
        ASIDE=1
        return 0
    fi
    OLD=".rockbox-old-$(date +%Y%m%d-%H%M%S)"
    say ""
    say "The .rockbox folder on this iPod isn't RockWheel's. It will be renamed"
    say "$OLD and stay on the iPod, and its settings and database"
    say "won't carry over to RockWheel."
    printf '%s ' "Rename it and install RockWheel? [y/N]"
    REPLY=""
    if ! read -r REPLY <&3 && [ -z "$REPLY" ]; then
        say ""
        [ "$DESCRIPTION_PUT" = 1 ] \
            && die "Renaming the .rockbox folder needs a yes, and no answer came. $(unchanged "") Run the installer in a terminal to answer."
        die "Nothing was changed: renaming the .rockbox folder needs a yes, and no answer came. Run the installer in a terminal to answer."
    fi
    case "$REPLY" in
        [yY]|[yY][eE][sS]) ASIDE=1 ;;
        *) die "Stopped. $(unchanged "Nothing was changed.")" ;;
    esac
}

# Stops before the archive's files go on if they don't fit: cut
# short, a copy leaves the new firmware with some of the old one's fonts and
# languages. What the archive replaces on the iPod gives its room back, so an
# update needs far less than a first install; a plain Rockbox folder that is
# moved aside gives none. 40 MB are kept spare for the file system's clusters
# and the ._ files unzip writes on a Mac until they are removed. A size that
# can't be read stops it too: df's POSIX form keeps a long device name on the
# volume's line, which some df builds wrap onto a line of its own.
check_room() {
    local zip="$1" mount="$2" moving="$3" need free have=0 done
    done=$(unchanged "Nothing has been changed on the iPod.")
    [ "$FRESH" = 1 ] && done="Run the installer again."
    need=$(unzip -l "$zip" | tail -1 | awk '{ print int($1 / 1024) + 1 }')
    case "$need" in ''|*[!0-9]*) die "Couldn't read the size of ${zip##*/}. $done" ;; esac
    if [ "$moving" != 1 ]; then
        have=$(unzip -Z1 "$zip" | grep -v '/$' | while IFS= read -r f; do
                   [ -f "$mount/$f" ] && stat -f %z "$mount/$f"
               done | awk '{ s += $1 } END { print int(s / 1024) }')
    fi
    free=$(df -Pk "$mount" 2>/dev/null | tail -1 | awk '{ print $4 }')
    case "$free" in ''|*[!0-9]*) die "Couldn't read the iPod's free space. $done" ;; esac
    need=$((need - have + 40960))
    if [ "$free" -lt "$need" ]; then
        case $OS in
            mac)   die "The iPod needs $(( (need - free) / 1024 + 1 )) MB more free space for this update. Free some up (remove a few albums in Finder) and run the installer again. $(unchanged "Nothing has been changed on the iPod.")" ;;
            linux) die "The iPod needs $(( (need - free) / 1024 + 1 )) MB more free space for this update. Free some up (remove a few albums from it) and run the installer again. $(unchanged "Nothing has been changed on the iPod.")" ;;
        esac
    fi
}

# The music partition's mount point; nothing if it isn't mounted. A
# classic's is the volume rwclassic found by its type and offset: its
# partition 2 is Apple's firmware area when it shows its whole disk.
music_mount() {
    if [ "$CLASSIC" = 1 ]; then
        printf '%s\n' "$CLASSIC_MOUNT"
        return
    fi
    case $OS in
        mac)   disk_value MountPoint "${DISK}s2" ;;
        linux) mount_point_linux ;;
    esac
}

# The music partition mounted if it isn't, in this shell rather than in a
# subshell of music_mount's: on Linux it may ask for the password, and it
# says what it did
mount_music() {
    [ "$CLASSIC" = 1 ] && return
    case $OS in
        mac)   diskutil mount "${DISK}s2" >/dev/null 2>&1 ;;
        linux) mount_linux ;;
    esac
}

# Before the bootloader goes on and before an old folder is moved aside, so
# that a refusal leaves the iPod as it was, but for a classic's description
# (unchanged); the question about another firmware's .rockbox too
# (decide_aside). A dry run mounts nothing: it says what it would ask if the
# partition is mounted.
ensure_room() {
    local mount=""
    if [ "$DRY_RUN" = 1 ]; then
        mount=$(music_mount)
        if [ "$CLASSIC$OS" = 0linux ] && [ -n "$mount" ] && ! writable_mount "$mount"; then
            say "    Would let go of the iPod's music partition, which you can't write to, and"
            say "    mount it again for you."
        fi
        [ -n "$mount" ] && decide_aside "$mount"
        return
    fi
    mount_music
    mount=$(music_mount)
    [ -n "$mount" ] && [ -d "$mount" ] || die "Couldn't mount the iPod's music partition."
    decide_aside "$mount"
    check_room "$FILES/$FIRMWARE" "$mount" "$ASIDE"
}

copy_firmware() {
    local mount=""
    step "Copying the firmware"
    if would "copy the files of $FIRMWARE to the iPod"; then
        return
    fi
    same_ipod
    mount_music
    mount=$(music_mount)
    [ -n "$mount" ] && [ -d "$mount" ] || die "Couldn't mount the iPod's music partition."
    CHANGED=1
    # Plain Rockbox's settings and database don't carry over: its folder goes
    # aside, as the person agreed (decide_aside)
    if [ "$ASIDE" = 1 ] && [ -d "$mount/.rockbox" ]; then
        mv "$mount/.rockbox" "$mount/$OLD" || die "Couldn't move the old .rockbox folder aside."
        say "    Your previous Rockbox folder is now $OLD on the iPod."
    fi
    unzip -oq "$FILES/$FIRMWARE" -d "$mount" || die "Copying failed. Is the iPod full?"
    find "$mount/.rockbox" -name '._*' -delete 2>/dev/null
    sync
}

# Rockbox's games for Extras > Games, in an archive of their own: asked about
# while they aren't on the iPod, then kept up to date with the firmware. The
# choice is kept on the iPod, so that an update keeps it: an empty
# .rockbox/no-extra-games for none of them, and .rockbox/extra-games with the
# chosen games' names, one a line, while some of them but not all are chosen.
# Neither file with the games there is all of them.

in_list() {
    local x="$1" y
    shift
    for y in "$@"; do [ "$x" = "$y" ] && return 0; done
    return 1
}
words() { echo $#; }
commas() { local IFS=,; local s="$*"; printf '%s' "${s//,/, }"; }

# The release's games, by their plugins right in the games' folder, in the
# archive's order
release_games() {
    unzip -Z1 "$FILES/$GAMES_ZIP" | sed -n "s#^$GAMES_DIR/\([a-z0-9_-]*\)\.rock\$#\1#p" | awk '!seen[$0]++' | tr '\n' ' '
}
former_names() { local g; for g in $FORMER_GAMES; do printf '%s ' "${g%%:*}"; done; }
former_files() {
    local g f
    for g in $FORMER_GAMES; do
        for f in $(printf '%s' "${g#*:}" | tr ',' ' '); do printf '%s\n' "$GAMES_DIR/$f"; done
    done
}

# The game a file right in the games' folder goes with, of those in $2, by
# buildzip.pl's rule as the app has it: the name up to the first dot is the
# game's, or starts with the game's and "_" (sokoban.levels goes with
# Sokoban); the longest name wins. Nothing for a file of no game's.
game_of() {
    local stem="${1%%.*}" g best=""
    for g in $2; do
        if [ "$stem" = "$g" ] || [ "${stem#"${g}"_}" != "$stem" ]; then
            [ ${#g} -gt ${#best} ] && best=$g
        fi
    done
    printf '%s' "$best"
}

# The games a .rockbox/extra-games names, in any case (a file made by hand):
# lines with # and anything that isn't a plugin's name skipped, each name
# once. A leading byte order mark, which Notepad and TextEdit may write, is
# no part of the first name.
read_chosen() {
    [ -f "$1" ] || return 0
    head -c 65536 "$1" | tr -d '\r' | LC_ALL=C sed $'1s/^\xef\xbb\xbf//; s/^[[:space:]]*//; s/[[:space:]]*$//' \
        | LC_ALL=C tr 'A-Z' 'a-z' | grep -E '^[a-z0-9_-]{1,64}$' | awk '!seen[$0]++' | head -256 | tr '\n' ' '
}

# --games=: each name one of the release's games, before anything changes
check_game_list() {
    local release g n=0
    [ "$GAMES" = some ] || return 0
    [ -f "$FILES/$GAMES_ZIP" ] || return 0    # none with this release: copy_games says so
    release=$(release_games)
    for g in $(printf '%s' "$GAME_LIST" | tr ',' ' '); do
        in_list "$g" $release || die "This release has no game called $g. Its games are $(commas $(printf '%s\n' $release | sort))."
        n=$((n + 1))
    done
    [ "$n" -gt 0 ] || die "--games= takes the games' names with commas between them, as in --games=sudoku,2048"
}

# Takes off the iPod the files of the games in $2 that aren't in $3: the ones
# the games' archive ($4, its file list) has for them and the former games'
# table lists, right in the games' folder, never one the firmware's archive
# has; with none kept, also the archive's files there of no game's. High
# scores and saves are in no archive, so they stay.
remove_games() {
    local mount="$1" games="$2" keep="$3" list="$4" fw f g
    fw=$(unzip -Z1 "$FILES/$FIRMWARE")
    { printf '%s\n' "$list"; former_files; } | while IFS= read -r f; do
        case "$f" in
            "$GAMES_DIR"/*/*|"$GAMES_DIR"/|"$GAMES_DIR"/.|"$GAMES_DIR"/..) continue ;;
            "$GAMES_DIR"/*) ;;
            *) continue ;;
        esac
        g=$(game_of "${f#"$GAMES_DIR"/}" "$games")
        if [ -n "$g" ]; then
            in_list "$g" $keep && continue
        elif [ -n "$keep" ]; then
            continue
        fi
        printf '%s\n' "$fw" | grep -Fxq -- "$f" && continue
        rm -f "$mount/$f"
    done
}

copy_games() {
    local mount files count size have=0 declined chosen kept="" known=0 release wanted="" g f all=0
    local -a entries=()
    if [ ! -f "$FILES/$GAMES_ZIP" ]; then    # a release or --from folder without them
        [ -n "$GAMES" ] && say "" && say "    There are no games with this release, so they were left as they are."
        return 0
    fi
    files=$(unzip -Z1 "$FILES/$GAMES_ZIP" | grep -v '/$')
    release=$(release_games)
    count=$(words $release)
    size=$(unzip -l "$FILES/$GAMES_ZIP" | tail -1 | awk '{ printf "%.1f", $1 / 1048576 }')
    mount=$(music_mount)
    declined="$mount/.rockbox/no-extra-games"
    chosen="$mount/.rockbox/extra-games"
    if [ -n "$mount" ]; then
        for g in $release $(former_names); do
            [ -f "$mount/$GAMES_DIR/$g.rock" ] && have=1
        done
        kept=$(read_chosen "$chosen")
        # a choice that names none of the games known (a typo) is no choice
        for g in $kept; do in_list "$g" $release $(former_names) && known=1; done
        [ "$known" = 1 ] || kept=""
    fi

    case "$GAMES" in
        yes) wanted=$release ;;
        no)  wanted="" ;;
        some)
            for g in $release; do
                in_list "$g" $(printf '%s' "$GAME_LIST" | tr ',' ' ') && wanted="$wanted $g"
            done ;;
        *)
            # as the iPod has them: the games chosen before (no-extra-games is
            # the newer word while none of them is there), all of them, none
            if [ -n "$kept" ] && { [ "$have" = 1 ] || [ ! -f "$declined" ]; }; then
                for g in $release; do in_list "$g" $kept && wanted="$wanted $g"; done
                say ""
                if [ -n "$wanted" ]; then
                    say "    The games you chose are kept: $(commas $wanted). To change them, run"
                    say "    this again with --games=NAME,NAME or --games for all of them at the end."
                fi
            elif [ "$have" = 1 ]; then
                wanted=$release
            else
                say ""
                if [ -n "$mount" ] && [ -f "$declined" ]; then
                    say "    The extra games are left out, as you chose before. To add them, run"
                    say "    this again with --games at the end."
                    return
                fi
                if [ "$DRY_RUN" = 1 ]; then
                    say "    Would ask whether to add $count games from Rockbox to Extras > Games."
                    return
                fi
                ask "Add $count games from Rockbox to Extras > Games? About $size MB. [y/N]"
                case "$REPLY" in
                    [yY]|[yY][eE][sS]) wanted=$release ;;
                    *)  same_ipod
                        [ -n "$mount" ] && : > "$declined"
                        say "    Not added, and not asked again. To add them later, run this again"
                        say "    with --games at the end."
                        return ;;
                esac
            fi ;;
    esac

    if [ -z "$wanted" ]; then
        step "Taking the extra games off the iPod"
        would "remove the $count games of Extras > Games that came with $GAMES_ZIP" && return
        same_ipod
        [ -n "$mount" ] || die "Couldn't find the iPod's music partition."
        remove_games "$mount" "$release $(former_names)" "" "$files"
        : > "$declined"
        rm -f "$chosen"
        sync
        return
    fi
    [ "$(words $wanted)" = "$count" ] && all=1
    step "Copying the games"
    if [ "$all" = 1 ]; then
        would "copy the files of $GAMES_ZIP to the iPod" && return
    else
        would "copy $(commas $wanted) from $GAMES_ZIP to the iPod, and take the other games off" && return
    fi
    same_ipod
    [ -n "$mount" ] || die "Couldn't find the iPod's music partition."
    if [ "$all" = 1 ]; then
        rm -f "$chosen"
        remove_games "$mount" "$(former_names)" "" ""
        unzip -oq "$FILES/$GAMES_ZIP" -d "$mount" || die "Copying the games failed. Is the iPod full?"
    else
        # the choice first: a run cut short keeps it, and the next one completes it
        { say "# The extra games to keep on this iPod, chosen in the RockWheel app or a script."
          say "# The others are taken off at each install or update."
          for g in $wanted; do say "$g"; done; } > "$chosen" || die "Couldn't write the choice of games on the iPod."
        rm -f "$declined"
        remove_games "$mount" "$release $(former_names)" "$wanted" "$files"
        # the chosen games' files, and the archive's of no game's
        while IFS= read -r f; do
            case "$f" in
                "$GAMES_DIR"/*/*) ;;
                "$GAMES_DIR"/*)
                    g=$(game_of "${f#"$GAMES_DIR"/}" "$release")
                    [ -n "$g" ] && ! in_list "$g" $wanted && continue ;;
            esac
            entries+=("$f")
        done <<< "$files"
        unzip -oq "$FILES/$GAMES_ZIP" "${entries[@]}" -d "$mount" || die "Copying the games failed. Is the iPod full?"
    fi
    find "$mount/.rockbox" -name '._*' -delete 2>/dev/null
    rm -f "$declined"
    sync
}

# Finder leaves playlist folders out of what it syncs to an iPod Video. Music knows
# them, by the same persistent IDs the iPod's database has for the playlists: a
# line for each folder and for each playlist in one, which RockWheel reads at the
# import after a sync.
read_folders() {
    osascript <<'APPLESCRIPT'
tell application "Music"
    set out to ""
    repeat with f in (every folder playlist)
        set par to "-"
        try
            set par to persistent ID of (parent of f)
        end try
        set out to out & "folder " & (persistent ID of f) & " " & par & " " & (name of f) & linefeed
    end repeat
    repeat with p in (every user playlist)
        try
            set par to persistent ID of (parent of p)
            set out to out & "playlist " & (persistent ID of p) & " " & par & linefeed
        end try
    end repeat
    return out
end tell
APPLESCRIPT
}

put_folders() {
    local mount lines count
    step "Reading your playlist folders from Music"
    lines=$(read_folders) || die "Couldn't read the playlists from Music. Allow the Terminal to control Music if macOS asks."
    count=$(printf '%s\n' "$lines" | grep -c '^folder ')
    say "    $count folders."
    mount=$(music_mount)
    [ -n "$mount" ] && [ -d "$mount/.rockbox" ] || die "The iPod's music partition isn't mounted, or RockWheel isn't on it."
    would "write them to .rockbox/playlist_folders.txt on the iPod" && return
    # whole or not at all: written beside it, then put in its place
    printf '# Playlist folders from Music, written by install.sh --folders\n%s\n' "$lines" \
        > "$mount/.rockbox/playlist_folders.tmp" \
        && mv -f "$mount/.rockbox/playlist_folders.tmp" "$mount/.rockbox/playlist_folders.txt" \
        || { rm -f "$mount/.rockbox/playlist_folders.tmp"; die "Couldn't write to the iPod."; }
    rm -f "$mount/.rockbox/._playlist_folders.txt" "$mount/.rockbox/._playlist_folders.tmp"
    sync
    say "    They show on the iPod after your next sync."
}

eject_ipod() {
    step "Ejecting"
    would "eject the iPod" && return
    diskutil eject "/dev/$DISK" >/dev/null 2>&1 || say "    Eject it from Finder before you unplug it."
}

# ---- Linux: the same steps through lsblk, sysfs, findmnt and udisksctl.
# DISK is the whole disk's name (sdb); ipodpatcher doesn't unmount anything
# here, so the script does it around a write.

# The iPod's music partition: sdb2 (loop0p2 for a disk name ending in a digit)
part_linux() {
    case "$DISK" in
        *[0-9]) printf '%sp2\n' "$DISK" ;;
        *)      printf '%s2\n' "$DISK" ;;
    esac
}

# USB disks whose vendor or model (SCSI INQUIRY) says iPod: Apple's firmware
# and RockWheel both answer "Apple" "iPod"
find_ipod_linux() {
    local found d tran id
    while :; do
        found=""
        while read -r d tran; do
            [ "$tran" = usb ] || continue
            id="$(lsblk -d -n -o VENDOR "/dev/$d" 2>/dev/null) $(lsblk -d -n -o MODEL "/dev/$d" 2>/dev/null)"
            case "$id" in
                *[iI][pP][oO][dD]*) found="$found $d" ;;
            esac
        done < <(lsblk -d -n -r -o NAME,TRAN 2>/dev/null)
        # shellcheck disable=SC2086 # the names, split on purpose
        set -- $found
        case $# in
            1) DISK=$1; DISK_ID=$(disk_id); return ;;
            0) say "No iPod found. Connect it with its cable: it should show up as a disk in"
               say "your file manager."
               ask "Press Return to look again, or type q to stop:"
               [ "$REPLY" = "q" ] && die "Stopped. Nothing was changed." ;;
            *) die "More than one iPod is connected. Leave only the one to install on." ;;
        esac
    done
}

sector_linux() { cat "/sys/block/$DISK/queue/logical_block_size" 2>/dev/null; }

# As read_disk; O_DIRECT, so that a read after ipodpatcher's write comes from
# the disk and not from the page cache it wrote through
read_disk_linux() {
    sudo dd if="/dev/$DISK" iflag=direct bs="$SECTOR" skip=$(( $1 / SECTOR )) count=$(( ($2 + SECTOR - 1) / SECTOR )) 2>/dev/null
}

sudo_linux() {  # [what it is for]
    local why="to read and write the iPod's disk directly"
    [ -n "${1:-}" ] && why=$1
    if [ "$(id -u)" = 0 ]; then
        # already root: sudo isn't needed, and may not be installed (Arch)
        command -v sudo >/dev/null 2>&1 || sudo() { "$@"; }
        return
    fi
    command -v sudo >/dev/null 2>&1 \
        || die "sudo isn't installed. Install it, or run this as root (su -), then run this again."
    say "Linux will ask for your password (sudo), $why."
    sudo -v && return
    # a Steam Deck's user has no password until one is set
    if grep -qsE '^ID="?steamos"?$' /etc/os-release; then
        die "No permission to reach the disk. On a Steam Deck, set a password first: run passwd in Konsole, then run this again."
    fi
    die "No permission to reach the disk."
}

# The music partition's mount point, or nothing
mount_point_linux() { findmnt -n -o TARGET --source "/dev/$(part_linux)" 2>/dev/null | head -1; }

# ---- The music volume, mounted as this user (C7 item 15), one way for every
# model: the Video's and the photo's music partition (mount_linux) and the
# classic's FAT32 (classic_fat_mount). Only a mount this user can write is
# used. One they can't write (root's, as a conversion run under sudo leaves
# it) is let go of only to be made again as theirs, and the run says so.

writable_mount() { [ -n "$1" ] && [ -d "$1" ] && [ -w "$1" ] && [ -x "$1" ]; }

music_noun() { if [ "$CLASSIC" = 1 ]; then echo "music volume"; else echo "music partition"; fi; }

# A mount this user can't write, let go of with sudo: through udisks, which
# may have made it for root, or else umount
let_go_linux() {  # <partition>
    sudo udisksctl unmount -b "$1" >/dev/null 2>&1 || sudo umount "$1" 2>/dev/null
}

# The partition mounted as this user's: through udisks, as the desktop mounts
# it; or, without udisks or where it refuses (polkit outside a desktop
# session), by mount(8) on the script's own folder with this user's uid and
# gid. A mount that appears meanwhile, as a desktop does once udisks lets go,
# is left to the caller to judge. The folder's place is said once, unless the
# caller says what was done ("again").
user_mount_linux() {  # <partition> [again]
    local what first=0
    what=$(music_noun)
    command -v udisksctl >/dev/null 2>&1 && udisksctl mount -b "$1" >/dev/null 2>&1 && return 0
    [ -z "$(findmnt -n -o TARGET --source "$1" 2>/dev/null | head -1)" ] || return 0
    classic_sudo "to mount the iPod for you" optional || return 1
    if [ -z "$OWN_MOUNT" ]; then
        OWN_MOUNT=$(mktemp -d "${TMPDIR:-/tmp}/rockwheel-ipod.XXXXXX") || { OWN_MOUNT=""; return 1; }
        first=1
    fi
    sudo mount -t vfat -o "uid=$(id -u),gid=$(id -g),umask=022,shortname=mixed,utf8,flush,noatime" \
        "$1" "$OWN_MOUNT" >/dev/null 2>&1 || return 1
    if [ "$first/${2:-}" = 1/ ]; then
        say "    RockWheel mounted the iPod's $what for you at"
        say "    $OWN_MOUNT"
    fi
    return 0
}

# What was done with a mount this user couldn't write: <where it is now>
said_remounted() {
    say "    The iPod's $(music_noun) was mounted where you can't write to it."
    say "    RockWheel let go of it and mounted it again for you, at"
    say "    $1"
}

# At exit: the script's own mount let go of, so that a run that stops part way
# leaves none behind, and its folder removed once empty (rmdir, never rm -r)
own_mount_gone() {
    [ -n "$OWN_MOUNT" ] || return 0
    if [ -n "$(findmnt -n -o SOURCE --mountpoint "$OWN_MOUNT" 2>/dev/null)" ]; then
        sync
        if ! sudo umount "$OWN_MOUNT" 2>/dev/null; then
            printf '\nThe iPod is still mounted. Before you unplug it, run:\n    sudo umount %s\n' \
                "$OWN_MOUNT" >&2
            return 0
        fi
    fi
    rmdir "$OWN_MOUNT" 2>/dev/null
}

# The music partition mounted for this user (user_mount_linux) if it isn't
# mounted, or mounted again as theirs if they can't write where it is
mount_linux() {
    local p m
    p="/dev/$(part_linux)"
    m=$(mount_point_linux)
    writable_mount "$m" && return 0
    if [ -z "$m" ]; then
        user_mount_linux "$p"
        return 0
    fi
    let_go_linux "$p" \
        || die "Couldn't unmount the iPod's music partition, which you can't write to. Close windows and apps using it, then run this again.$(nothing_changed)"
    user_mount_linux "$p" again
    m=$(mount_point_linux)
    writable_mount "$m" \
        || die "RockWheel let go of the iPod's music partition, which you can't write to, and couldn't mount it again for you. Unplug the iPod, connect it again and run this again.$(nothing_changed)"
    said_remounted "$m"
}

# A mount of the music volume let go of: the script's own by umount itself,
# since udisks takes a mount it didn't make for root's and may ask for a
# password; any other through udisks, or else umount
unmount_one_linux() {  # <partition> <its mount point>
    if [ -n "$OWN_MOUNT" ] && [ "$2" = "$OWN_MOUNT" ]; then
        sudo umount "$OWN_MOUNT" 2>/dev/null
        return
    fi
    { command -v udisksctl >/dev/null 2>&1 && udisksctl unmount -b "$1" >/dev/null 2>&1; } \
        || sudo umount "$1" 2>/dev/null
}

# Before ipodpatcher writes the firmware partition, with or without udisks:
# an install's copy_firmware mounts it again, an uninstall ejects the iPod
unmount_linux() {
    local m
    m=$(mount_point_linux)
    [ -n "$m" ] || return 0
    unmount_one_linux "/dev/$(part_linux)" "$m" \
        || die "Couldn't unmount the iPod. Close windows and apps using it, then run this again."
}

# After a write to the whole disk, udev reads its partition table again and
# the music partition goes away for a moment
settle_linux() {
    local i=0
    command -v udevadm >/dev/null 2>&1 && udevadm settle 2>/dev/null
    while [ ! -b "/dev/$(part_linux)" ] && [ $i -lt 20 ]; do
        sleep 0.5; i=$((i + 1))
    done
}

eject_ipod_linux() {
    local p m
    p="/dev/$(part_linux)"
    step "Ejecting"
    would "eject the iPod" && return
    sync
    m=$(mount_point_linux)
    if command -v udisksctl >/dev/null 2>&1; then
        # unmounted, then the USB port's power off: the iPod says it's safe.
        # In a subshell that doesn't exec it: bash's own word of a crash
        # (udisksctl 2.9 on a disk without a drive) goes to its stderr too.
        { [ -z "$m" ] || unmount_one_linux "$p" "$m"; } \
            && (udisksctl power-off -b "/dev/$DISK"; exit $?) >/dev/null 2>&1 && return
    elif { [ -z "$m" ] || unmount_one_linux "$p" "$m"; } \
            && sudo eject "/dev/$DISK" 2>/dev/null; then
        return
    fi
    say "    Eject it in your file manager before you unplug it."
}

# As fetch_patcher, with ipodpatcher's Linux build for this processor and its
# checksum file; SHA256SUMS too, for the model's files. A release before
# RockWheel 2.2.0 has no Linux files.
fetch_patcher_linux() {
    local name="ipodpatcher-linux-$ARCH" f
    step "Getting the files"
    if [ -n "$FROM" ]; then
        WORK=""
        FILES="$FROM"
    else
        WORK=$(mktemp -d "${TMPDIR:-/tmp}/rockwheel.XXXXXX") || die "Couldn't make a temporary folder."
        FILES="$WORK"
        for f in "$name" SHA256SUMS-linux SHA256SUMS; do
            say "    $f"
            fetch "$f"
            case $? in
                0) ;;
                2) [ "$f" = SHA256SUMS ] || die "This release has no RockWheel files for Linux yet. The manual steps are in docs/advanced.md."
                   die "Couldn't download $f from $RELEASE_URL" ;;
                *) die "Couldn't download $f from $RELEASE_URL" ;;
            esac
        done
        check_sum SHA256SUMS-linux "$name" || die "The download is damaged: its checksums don't match."
    fi
    [ -f "$FILES/$name" ] || die "$name is missing from $FILES"
    from_sum SHA256SUMS-linux "$name"
    chmod +x "$FILES/$name"
    PATCHER="$FILES/$name"
}

# unzip's four forms here (-p ZIP NAME, -l ZIP, -Z1 ZIP, -oq ZIP [NAME...]
# -d DIR) by bsdtar or Python, for a system without unzip (Arch's base). With
# names, the archive's own as -Z1 lists them, only those are extracted.
unzip_linux() {
    local mode=$1 zip=$2 arg=${3:-} n
    local -a names=() files=()
    case "$mode" in -p|-l|-Z1|-oq) ;; *) die "unzip $*: not expected here" ;; esac
    if [ "$mode" = -oq ]; then
        shift 2
        while [ $# -gt 0 ] && [ "$1" != -d ]; do names+=("$1"); shift; done
        [ $# = 2 ] || die "unzip -oq $zip: not expected here"
        arg=$2
    fi
    if command -v bsdtar >/dev/null 2>&1; then
        case "$mode" in
            -p)  bsdtar -xOf "$zip" "$arg" ;;
            -l)  bsdtar -tvf "$zip" | awk '{ s += $5; n++ } END { printf "%d %d files\n", s, n }' ;;
            -Z1) bsdtar -tf "$zip" ;;
            # as root, bsdtar would give each file its owner, which a FAT
            # volume mounted for the desktop's user refuses (and its mode,
            # which FAT ignores)
            -oq)
                # bsdtar takes a directory's name for all of its files, so a
                # directory named is only made
                for n in ${names[@]+"${names[@]}"}; do
                    case "$n" in */) mkdir -p "$arg/$n" || return ;; *) files+=("$n") ;; esac
                done
                [ ${#names[@]} -gt 0 ] && [ ${#files[@]} = 0 ] && return
                bsdtar -xf "$zip" -C "$arg" --no-same-owner --no-same-permissions ${files[@]+"${files[@]}"} ;;
        esac
        return
    fi
    python3 -I - "$mode" "$zip" "$arg" ${names[@]+"${names[@]}"} <<'PY'
import os, sys, time, zipfile
mode, path, arg = sys.argv[1:4]
names = set(sys.argv[4:])
with zipfile.ZipFile(path) as z:
    if mode == "-p":
        sys.stdout.buffer.write(z.read(arg))
    elif mode == "-l":
        infos = z.infolist()
        print(sum(i.file_size for i in infos), len(infos), "files")
    elif mode == "-Z1":
        for n in z.namelist():
            print(n)
    else:
        infos = [i for i in z.infolist() if not names or i.filename in names]
        # a name the archive hasn't fails, as unzip's does
        if names - {i.filename for i in infos}:
            sys.exit(11)
        for i in infos:
            out = z.extract(i, arg)
            if not i.is_dir():
                t = time.mktime(i.date_time + (0, 0, -1))
                os.utime(out, (t, t))
PY
}

# Stand-ins on Linux for the Mac's tools, with the Mac's options as this
# script uses them, so the steps both share stay as they are
if [ "$OS" = linux ]; then
    # shasum is Perl's and not on every system; sha256sum prints the same
    shasum() {
        [ "${1:-} ${2:-}" = "-a 256" ] || die "shasum $*: not expected here"
        shift 2
        sha256sum "$@"
    }
    # GNU stat: stat -f %z is a file's size on a Mac
    stat() {
        if [ "${1:-}" = -f ] && [ "${2:-}" = %z ]; then
            shift 2
            command stat -c %s "$@"
        else
            command stat "$@"
        fi
    }
    # Ubuntu's desktop has wget and no curl: curl's two uses here,
    # -fsSL -o FILE URL and -sSL -o FILE -w '%{http_code}' URL, by wget
    if ! command -v curl >/dev/null 2>&1; then
        command -v wget >/dev/null 2>&1 || die "This needs curl or wget. Install one of them and run this again."
        curl() {
            local out="" url="" code=0 fail=0
            while [ $# -gt 0 ]; do
                case "$1" in
                    -o) shift; out=$1 ;;
                    -w) shift; code=1 ;;
                    -fsSL) fail=1 ;;
                    -*) ;;
                    *) url=$1 ;;
                esac
                shift
            done
            if [ "$code" = 1 ]; then
                # the last status line, after the redirects; none: no answer
                code=$(wget -S -O "$out" "$url" 2>&1 >/dev/null | awk '$1 ~ /^HTTP\// { c = $2 } END { print c + 0 }')
                [ "$code" != 0 ] || { printf '000'; return 1; }
                printf '%s' "$code"
                return 0
            fi
            [ "$fail" = 1 ] || die "curl: not expected here"
            wget -q -O "$out" "$url"
        }
    fi
    if ! command -v unzip >/dev/null 2>&1; then
        command -v bsdtar >/dev/null 2>&1 || command -v python3 >/dev/null 2>&1 \
            || die "This needs unzip. Install it and run this again."
        unzip() { unzip_linux "$@"; }
    fi
fi

# ---- The iPod classic, through rwclassic, the app's own code for it as a
# program (RockWheel-Installer's core/src/bin/rwclassic.rs): it tells which of
# its two views of its disk the iPod shows and how the disk is laid out, reads
# Apple's description of the iPod, converts it to FAT32 in Apple's place and
# sends a bootloader through the iPod's update mode (DFU). Apple's disk mode
# shows only the part of the disk Apple's software uses; RockWheel, Rockbox and
# the bootloaders show the whole disk, where partition 2 is Apple's firmware
# area. Nothing here reaches a partition by its number, and nothing but files
# is written while the iPod shows its whole disk.

# USB devices as vid:pid in hex, a line each
usb_ids() {
    local d
    case $OS in
        mac)   ioreg -p IOUSB -l -w0 2>/dev/null | awk '
                   /\+-o / { v = p = "" }
                   /"idVendor" = [0-9]/ { v = $NF }
                   /"idProduct" = [0-9]/ { p = $NF }
                   v != "" && p != "" { printf "%04x:%04x\n", v, p; v = p = "" }' ;;
        linux) for d in /sys/bus/usb/devices/*; do
                   [ -f "$d/idVendor" ] && [ -f "$d/idProduct" ] \
                       && printf '%s:%s\n' "$(cat "$d/idVendor")" "$(cat "$d/idProduct")"
               done ;;
    esac
}

# The volume's firmware, RockWheel's or Rockbox's, is the classic's
says_classic() {  # <mount>
    head -c 65536 "$1/.rockbox/rockbox-info.txt" 2>/dev/null | tr -d '\r' | grep -qx 'Target: ipod6g'
}

# RockWheel's plain drive (0781:5567, "RockWheel Drive"), which any RockWheel
# iPod without its GUID shows, with a volume whose firmware is the classic's
plain_classic() {
    local d p m
    case $OS in
        mac)   for d in $(diskutil list external physical 2>/dev/null | sed -n 's#^/dev/\(disk[0-9]*\).*#\1#p'); do
                   case "$(disk_value MediaName "$d")" in *"RockWheel Drive"*) ;; *) continue ;; esac
                   for p in $(diskutil list "$d" 2>/dev/null | awk -v d="$d" 'index($NF, d "s") == 1 { print $NF }'); do
                       m=$(disk_value MountPoint "$p")
                       [ -n "$m" ] && says_classic "$m" && return 0
                   done
               done ;;
        linux) for d in /sys/block/*; do
                   case "$(cat "$d/device/model" 2>/dev/null)" in *"RockWheel Drive"*) ;; *) continue ;; esac
                   for p in "$d/${d##*/}"*; do
                       [ -d "$p" ] || continue
                       m=$(findmnt -n -o TARGET --source "/dev/${p##*/}" 2>/dev/null | head -1)
                       [ -n "$m" ] && says_classic "$m" && return 0
                   done
               done ;;
    esac
    return 1
}

# An iPod classic is connected, before ipodpatcher looks at anything: Apple's
# USB ID for the classic (05ac:1261), or the plain drive. Another iPod beside it
# (Apple's iPod IDs, 05ac:1200 to 126f) stops the run, as find_ipod would.
classic_connected() {
    local ids apple plain=0
    ids=$(usb_ids)
    apple=$(printf '%s\n' "$ids" | grep -c '^05ac:12[0-6][0-9a-f]$')
    if ! printf '%s\n' "$ids" | grep -qx '05ac:1261'; then
        printf '%s\n' "$ids" | grep -qx '0781:5567' && plain_classic || return 1
        plain=1
    fi
    [ $((apple + plain)) -le 1 ] || die "More than one iPod is connected. Leave only the one to install on."
}

# rwclassic for this computer, checked by the checksum file its platform's
# ipodpatcher is in; SHA256SUMS too, for the classic's files
fetch_rwclassic() {
    local name sums list f
    case $OS in
        mac)   name=rwclassic sums=SHA256SUMS list="rwclassic SHA256SUMS" ;;
        linux) name="rwclassic-linux-$ARCH" sums=SHA256SUMS-linux list="rwclassic-linux-$ARCH SHA256SUMS-linux SHA256SUMS" ;;
    esac
    step "Getting the files"
    if [ -n "$FROM" ]; then
        WORK=""
        FILES="$FROM"
    else
        # ipodpatcher's folder, when an iPod classic showed up only after it came
        [ -n "$WORK" ] || WORK=$(mktemp -d "${TMPDIR:-/tmp}/rockwheel.XXXXXX") || die "Couldn't make a temporary folder."
        FILES="$WORK"
        for f in $list; do
            say "    $f"
            fetch "$f"
            case $? in
                0) ;;
                2) [ "$f" = SHA256SUMS ] || die "This release has no RockWheel for the iPod classic yet."
                   die "Couldn't download $f from $RELEASE_URL" ;;
                *) die "Couldn't download $f from $RELEASE_URL" ;;
            esac
        done
        check_sum "$sums" "$name" || die "The download is damaged: its checksums don't match."
    fi
    [ -f "$FILES/$name" ] || die "$name is missing from $FILES"
    from_sum "$sums" "$name"
    chmod +x "$FILES/$name"
    [ "$OS" = mac ] && xattr -d com.apple.quarantine "$FILES/$name" 2>/dev/null
    RWCLASSIC="$FILES/$name"
}

# The keys rwclassic prints (C7), one key=value a line, the value to the end
# of its line
CLASSIC_KEYS="disk usb view layout block bytes fat_offset fat_bytes mount window_offset
    content target version bootloader bootloader_role family latest ok identity state
    outcome returned seconds error"

# Its output as <prefix>_<key>, for the keys above only; the others empty
classic_values() {  # <prefix> <output>
    local line k
    for k in $CLASSIC_KEYS; do printf -v "$1_$k" '%s' ""; done
    while IFS= read -r line; do
        for k in $CLASSIC_KEYS; do
            [ "${line%%=*}" = "$k" ] && printf -v "$1_$k" '%s' "${line#*=}"
        done
    done <<< "$2"
}

# What rwclassic said on a failure: its error= line, then the last lines of
# what it wrote to stderr
classic_said() {  # [prefix of its values]
    local v="${1:-NONE}_error" e=""
    [ -n "${1:-}" ] && e=${!v:-}
    [ -n "$e" ] || [ -s "$SCRATCH/err" ] || return 0
    printf '\n' >&2
    [ -n "$e" ] && printf '    %s\n' "$e" >&2
    [ -s "$SCRATCH/err" ] && grep -v '^[[:space:]]*$' "$SCRATCH/err" | tail -5 | sed 's/^/    /' >&2
    return 0
}

# The bootloader the classic reported (C4) is one RockWheel writes or keeps,
# not one it replaces (C7's bootloader_role)
classic_ours() {
    case "$FIND_bootloader/$FIND_bootloader_role" in
        known:*/writes|known:*/kept) return 0 ;;
    esac
    return 1
}

# sudo's password, asked once, saying what it is for; with "optional", 1
# rather than a stop when it isn't given
classic_sudo() {  # <what for> [optional]
    sudo -n true 2>/dev/null && return 0
    case $OS in
        mac)   say "macOS will ask for your password, $1."
               sudo -v && return 0
               [ "${2:-}" = optional ] && return 1
               die "No permission to reach the disk. Nothing was changed." ;;
        linux) if [ "${2:-}" = optional ] && [ "$(id -u)" != 0 ]; then
                   command -v sudo >/dev/null 2>&1 || return 1
                   say "Linux will ask for your password (sudo), $1."
                   sudo -v
                   return
               fi
               sudo_linux "$1" ;;
    esac
}

# The classic and its state (C1), into FIND_<key>, DISK and CLASSIC_MOUNT.
# CLASSIC_SEEN: its disk was found in this run, which rwclassic dfu --seen
# stands for (C7)
classic_find() {
    local out code
    while :; do
        out=$("$RWCLASSIC" find 2>"$SCRATCH/err")
        code=$?
        classic_values FIND "$out"
        case $code in
            0) break ;;
            4) say "No iPod classic found to install on, or more than one. Leave only the one"
               say "connected, and wait until it shows up as a disk."
               ask "Press Return to look again, or type q to stop:"
               [ "$REPLY" = "q" ] && die "Stopped. Nothing was changed." ;;
            5) die "No permission to look at the iPod's disk. Nothing was changed." ;;
            6) die "Couldn't read the iPod's disk. Unplug it, connect it again and run this again. Nothing was changed." ;;
            *) classic_said FIND; die "Couldn't look at the iPod. Nothing was changed." ;;
        esac
    done
    DISK=${FIND_disk#/dev/}
    CLASSIC_MOUNT=$FIND_mount
    classic_disk_ok || die "Couldn't look at the iPod. Nothing was changed."
    CLASSIC_SEEN=1
}

# DISK is a whole disk's name, as diskutil and the kernel give it
classic_disk_ok() {
    case $OS/$DISK in
        mac/disk[0-9]|mac/disk[0-9][0-9]|mac/disk[0-9][0-9][0-9]) return 0 ;;
        linux/[a-z]*) case "$DISK" in *[!a-z0-9]*) return 1 ;; esac; return 0 ;;
    esac
    return 1
}

# find's mount is one the user can write: only then is it used (C7 item 15)
classic_usable() { writable_mount "$CLASSIC_MOUNT"; }

# On Linux, the classic's FAT32 mounted for the user as the Video's is
# (user_mount_linux), then found again. A mount the user can't write is let go
# of first, with sudo, and only once its FAT32 is found to mount again:
# rwclassic convert, run as root, has udisks mount the new FAT32 for root
# (uid 0, under /run/media/root). The partition is chosen by what it is, FAT
# (lsblk's FSTYPE) and starting at find's fat_offset (sysfs' start, in
# 512-byte units), never by its number: in the whole disk's view partition 2
# is Apple's firmware area. 0 once the volume is usable. A dry run mounts
# nothing and lets go of nothing: it says what it would do.
classic_fat_mount() {
    local p name start dev="" n=0 held=""
    [ "$OS" = linux ] || return 1
    classic_usable && return 0
    if [ -n "$CLASSIC_MOUNT" ]; then
        CLASSIC_FOREIGN=1
        held=$(findmnt -n -o SOURCE --mountpoint "$CLASSIC_MOUNT" 2>/dev/null | head -1)
        case "$held" in "/dev/$DISK"[0-9]*|"/dev/${DISK}p"[0-9]*) ;; *) return 1 ;; esac
    fi
    case "$FIND_layout" in apple_fat|physical) ;; *) return 1 ;; esac
    case "$FIND_fat_offset" in ''|*[!0-9]*) return 1 ;; esac
    for p in /sys/block/"$DISK"/"$DISK"*; do
        [ -f "$p/partition" ] || continue
        name=${p##*/} start=$(cat "$p/start" 2>/dev/null)
        case "$start" in ''|*[!0-9]*) continue ;; esac
        [ "$((start * 512))" = "$FIND_fat_offset" ] || continue
        [ "$(lsblk -n -o FSTYPE "/dev/$name" 2>/dev/null)" = vfat ] || continue
        dev=/dev/$name n=$((n + 1))
    done
    [ "$n" = 1 ] || return 1
    if [ -n "$held" ]; then
        if would "let go of the iPod's music volume, which you can't write to"; then
            CLASSIC_MOUNT_TRY=would
        else
            classic_sudo "to mount the iPod's music volume for you" optional || return 1
            let_go_linux "$held" || return 1
        fi
        CLASSIC_MOUNT=""
    fi
    if would "mount the iPod's music volume for you"; then
        CLASSIC_MOUNT_TRY=would
        return 1
    fi
    CLASSIC_MOUNT_TRY=failed
    # mounted by the user, or by the desktop as udisks let go
    user_mount_linux "$dev" ${held:+again}
    classic_find
    if ! classic_usable; then
        if [ -n "$held" ]; then
            say "    RockWheel let go of the iPod's music volume, which you can't write to, but"
            say "    couldn't mount it again for you."
        fi
        return 1
    fi
    CLASSIC_MOUNT_TRY=""
    if [ -n "$held" ]; then
        said_remounted "$CLASSIC_MOUNT"
    fi
    return 0
}

# A mount the user can't write is never written to, and never called missing
# (C7 item 15)
classic_need_usable() {
    classic_usable && return 0
    [ -z "$CLASSIC_MOUNT" ] && [ "$CLASSIC_FOREIGN" = 0 ] && return 0
    die "RockWheel can't write to the iPod's music volume. Unplug the iPod, connect it again and run this again. Nothing was changed."
}

# Apple's description of the iPod is whole: at most 15,376 bytes, ending in
# </plist> with white space left out, an iPod classic's (FamilyID 11). The
# firmware gives Finder the file only when it ends so and is this iPod's, and
# its own description otherwise (firmware/usbstack/usb_storage.c)
description_whole() {  # <file>
    local size flat
    [ -f "$1" ] || return 1
    size=$(wc -c < "$1" | tr -d ' ')
    [ "$size" -gt 0 ] && [ "$size" -le 15376 ] || return 1
    flat=$(LC_ALL=C tr -d ' \t\r\n' < "$1" | LC_ALL=C tr '\000' '@')
    case "$flat" in *'</plist>') ;; *) return 1 ;; esac
    case "$flat" in *'<key>FamilyID</key><integer>11</integer>'*) ;; *) return 1 ;; esac
}

description_guid() {  # <file>
    LC_ALL=C tr -d ' \t\r\n' < "$1" \
        | sed -n 's#.*<key>FireWireGUID</key><string>\([0-9A-Fa-f]\{16\}\)</string>.*#\1#p' | tr a-f A-F
}

# Apple's description, read in Apple's disk mode, to $SCRATCH/description;
# with "gate", Apple's software has to be the latest for the iPod first: an
# Update in Finder afterwards removes RockWheel's bootloader
classic_describe() {  # [gate]
    local out code q
    rm -f "$SCRATCH/description"
    if [ "$OS" = linux ]; then
        if [ "${1:-}" = gate ]; then
            classic_sudo "to read the iPod's description from its disk"
        elif ! classic_sudo "to read the iPod's description from its disk" optional; then
            classic_no_description
            return 0
        fi
        out=$(sudo "$RWCLASSIC" describe --disk "$DISK" --out "$SCRATCH/description" 2>"$SCRATCH/err")
    else
        out=$("$RWCLASSIC" describe --disk "$DISK" --out "$SCRATCH/description" 2>"$SCRATCH/err")
    fi
    code=$?
    classic_values DESC "$out"
    if [ "${1:-}" != gate ]; then
        description_whole "$SCRATCH/description" || classic_no_description
        return 0
    fi
    # ok= comes whenever a description was read, also one describe won't write
    # as the iPod's (exit 2, C7)
    case "$code/$DESC_ok" in
        0/yes|2/yes) return 0 ;;
        0/old|2/old) case $OS in
                   mac)   die "This iPod has Apple's software $DESC_version, and RockWheel needs $DESC_latest. Update it before RockWheel goes on: an Update in Finder afterwards removes RockWheel's bootloader. Select the iPod in Finder and click Update, not Restore: Update keeps your music. Then run this again. Nothing was changed." ;;
                   linux) die "This iPod has Apple's software $DESC_version, and RockWheel needs $DESC_latest. Update it before RockWheel goes on: an Update afterwards removes RockWheel's bootloader. Update it with Finder on a Mac or iTunes on Windows (Update, not Restore: Update keeps your music), then run this again. Nothing was changed." ;;
               esac ;;
    esac
    say ""
    say "RockWheel couldn't read which Apple software this iPod has. On the iPod, open"
    if [ -n "$DESC_latest" ]; then
        say "Settings > About. The Version line must say $DESC_latest."
        q="Type yes if it says $DESC_latest, anything else to stop:"
    else
        say "Settings > About. The Version line must be the latest Apple has for it, as an"
        say "Update in Finder or iTunes makes it."
        q="Type yes if it is, anything else to stop:"
    fi
    if [ "$DRY_RUN" = 1 ]; then
        say "    Would ask: $q"
        return 0
    fi
    ask "$q"
    [ "$REPLY" = "yes" ] || die "Stopped. Nothing was changed."
}

# An update that read no description (C7 item 12) goes on: what Finder is given
# until one is read, the firmware's 6.5G template where the file isn't whole
classic_no_description() {
    say ""
    if description_whole "$CLASSIC_MOUNT/iPod_Control/Device/SysInfoExtended"; then
        say "The iPod's description stays as it is, for $RESTORE_IN."
    else
        say "Until RockWheel reads this iPod's own description,"
        say "$RESTORE_IN shows it as a 120 GB iPod classic."
    fi
}

# The description where the firmware serves it from (C5): a whole one of this
# iPod's, when the iPod has none, or one that isn't whole or isn't its own
put_description() {
    local dir="$CLASSIC_MOUNT/iPod_Control/Device" new="$SCRATCH/description"
    description_whole "$new" || return 0
    if [ -n "$CLASSIC_MOUNT" ] && description_whole "$dir/SysInfoExtended" \
            && [ "$(description_guid "$dir/SysInfoExtended")" = "$(description_guid "$new")" ]; then
        return 0
    fi
    would "put the iPod's own description, for Finder, in iPod_Control/Device/SysInfoExtended" && return 0
    [ -n "$CLASSIC_MOUNT" ] || die "Couldn't find the iPod's music partition."
    mkdir -p "$dir" && cp "$new" "$dir/SysInfoExtended.tmp" \
        && mv -f "$dir/SysInfoExtended.tmp" "$dir/SysInfoExtended" \
        || { rm -f "$dir/SysInfoExtended.tmp"; die "Couldn't write to the iPod."; }
    DESCRIPTION_PUT=1
    rm -f "$dir/._SysInfoExtended" "$dir/._SysInfoExtended.tmp"
}

# Apple's layout, with an empty FAT32 where Apple's software and RockWheel's
# bootloader both find it (C2); only in Apple's disk mode, after ERASE. The
# plan is taken before the question: the conversion refuses a disk that has
# changed since.
classic_convert() {
    local out code
    say ""
    case "$FIND_layout" in
        mac)  say "This iPod is Mac-formatted, and RockWheel needs FAT32." ;;
        misplaced_fat)
              say "This iPod's music volume isn't where the iPod classic needs it: RockWheel starts"
              say "only from the place Apple puts it, and formatting it there again erases it." ;;
        unfinished)
              say "The iPod's change to FAT32 didn't finish. RockWheel can do it again." ;;
    esac
    say "CONVERTING ERASES EVERYTHING ON THE IPOD: music, photos and anything else you"
    case $OS in
        mac)   say "keep on it. When RockWheel is installed, a sync from Finder brings back what's"
               say "in your Music library; plays and ratings not yet synced to the Mac are lost, so"
               say "sync once first." ;;
        linux) say "keep on it. Copy off what you want to keep first; plays and ratings not yet"
               say "synced to a Mac or a PC are lost." ;;
    esac
    say "Apple's software stays on the iPod classic, beside RockWheel."
    classic_sudo "to read and write the iPod's disk directly"
    out=$(sudo "$RWCLASSIC" plan --disk "$DISK" 2>"$SCRATCH/err")
    code=$?
    classic_values PLAN "$out"
    if [ "$code" != 0 ] || [ -z "$PLAN_identity" ]; then
        classic_said PLAN
        die "RockWheel can't convert this iPod. Nothing was changed."
    fi
    [ "$DRY_RUN" = 1 ] || confirm_erase
    step "Converting the iPod to FAT32"
    would "write Apple's layout and an empty FAT32 volume to /dev/$DISK" && return
    if [ "$OS" = mac ]; then
        diskutil unmountDisk "/dev/$DISK" >/dev/null 2>&1 \
            || die "Couldn't unmount the iPod. Close Finder windows and apps using it, then run this again. Nothing was changed."
    fi
    out=$(sudo "$RWCLASSIC" convert --disk "$DISK" --identity "$PLAN_identity" --confirm ERASE 2>"$SCRATCH/err")
    code=$?
    classic_values CONV "$out"
    case $code in
        0) ;;
        1|2|4) classic_said CONV; die "The iPod wasn't converted. Nothing was changed." ;;
        3) [ "$CONV_state" = converted ] || classic_said CONV
           case "$CONV_state" in
               restored)   die "Converting failed, and the iPod was put back as it was. Nothing was changed." ;;
               unfinished) die "Converting stopped part way: the iPod is erased, but not yet FAT32. Run this again to do it once more." ;;
               converted)  # not seen mounted within rwclassic's wait: once more, as below
                           classic_find
                           classic_fat_mount
                           [ "$FIND_layout" = apple_fat ] && classic_usable && return 0
                           die "The iPod is converted, but its new volume can't be used yet. Unplug it, connect it again and run this again." ;;
               *)          die "Converting failed after it began. Restore the iPod in $RESTORE_IN: that erases it. Then run this again." ;;
           esac ;;
        5) die "No permission to write the iPod's disk. Nothing was changed." ;;
        6) die "Couldn't read the iPod's disk. Nothing was changed." ;;
        *) classic_said CONV; die "Converting failed." ;;
    esac
    classic_find
    classic_fat_mount
    [ "$FIND_layout" = apple_fat ] && classic_usable \
        || die "The iPod is converted, but its new volume can't be used yet. Unplug it, connect it again and run this again."
}

# Ejected, so that RockWheel or Apple's disk mode lets go of the disk. Before
# the update mode, only unmounted on Linux: udisks' power-off would take the
# iPod off the bus, its update mode too.
classic_eject() {  # [dfu]
    local dev=""
    step "Ejecting"
    would "eject the iPod" && return
    sync
    case $OS in
        mac)   if diskutil eject "/dev/$DISK" >/dev/null 2>&1; then
                   [ "${1:-}" = dfu ] && CLASSIC_LEFT=1
                   return
               fi ;;
        linux) [ -n "$CLASSIC_MOUNT" ] && dev=$(findmnt -n -o SOURCE --mountpoint "$CLASSIC_MOUNT" 2>/dev/null | head -1)
               if [ -z "$dev" ] || unmount_one_linux "$dev" "$CLASSIC_MOUNT"; then
                   [ "${1:-}" = dfu ] && { CLASSIC_LEFT=1; return; }
                   (udisksctl power-off -b "/dev/$DISK"; exit $?) >/dev/null 2>&1 && return
                   sudo eject "/dev/$DISK" 2>/dev/null && return
               fi ;;
    esac
    if [ "${1:-}" = dfu ]; then
        case $OS in
            mac)   die "Couldn't eject the iPod. Close Finder windows and apps using it. ${RESUME:-Nothing was changed.}" ;;
            linux) die "Couldn't eject the iPod. Close windows and apps using it. ${RESUME:-Nothing was changed.}" ;;
        esac
    fi
    case $OS in
        mac)   say "    Eject it from Finder before you unplug it." ;;
        linux) say "    Eject it in your file manager before you unplug it." ;;
    esac
}

dfu_steps() {
    say ""
    say "Put the iPod into its update mode:"
    say "  1. Keep the iPod connected."
    say "  2. Slide the Hold switch on, then off."
    say "  3. Press and hold Menu and the centre button. After about 6 seconds the iPod"
    say "     restarts."
    say "  4. Keep holding for about 8 seconds more, until the screen stays black. Then"
    say "     let go."
    say ""
    say "Waiting up to 3 minutes for the iPod in update mode. Follow the steps now."
}

# A try that didn't succeed, in the app's words for it (C8); 0 when the
# person can try again
dfu_failed() {  # <outcome> <install|uninstall>
    say ""
    case "$1/$2" in
        taken_over/*)
            case $OS in
                mac)   say "Your Mac took over the iPod first. A moment after an iPod enters update mode,"
                       say "macOS loads Apple's recovery into it, and RockWheel can't use it then." ;;
                linux) say "Another program took over the iPod first, and RockWheel can't use it then." ;;
            esac
            say "Nothing was changed. Hold Menu and the centre button until the iPod restarts,"
            say "then try again."
            return 0 ;;
        send_failed/*|not_run/*)
            say "The bootloader didn't reach the iPod. Nothing was changed. Hold Menu and the"
            say "centre button until the iPod restarts, then try again."
            return 0 ;;
        no_device/*)
            say "The iPod didn't appear in update mode. Nothing was changed. Try the steps again."
            return 0 ;;
        several_devices/*)
            say "More than one iPod is in update mode. Nothing was changed. Leave only the one to"
            say "install on connected, then try again."
            return 0 ;;
        refused/uninstall)
            say "The iPod didn't take the change, and it starts as before: Apple's software isn't"
            say "behind RockWheel's bootloader in its memory. Nothing was changed." ;;
        refused/*)
            say "The iPod didn't take the bootloader, and it starts as before. Did you hear one"
            say "low tone, or two?"
            [ "$DRY_RUN" = 1 ] && return 1
            ask "Type 1 or 2, or press Return if you aren't sure:"
            if [ "$REPLY" = 2 ]; then
                NO_RESUME=1
                say "There's no room for it in the iPod's memory. Nothing was changed. Please report"
                say "this at https://github.com/$REPO/issues, with what this window says."
            else
                say "Nothing was changed."
            fi ;;
        damaged/*)
            NO_RESUME=1
            say "The iPod's start-up memory may be damaged. Restore it in $RESTORE_IN: that"
            say "erases it. Your music comes back with a sync." ;;
        no_return/uninstall)
            say "The iPod hasn't come back. If it starts Apple's software, RockWheel's"
            say "bootloader is removed. If the screen is black, hold Menu and the centre button"
            say "until the iPod restarts." ;;
        no_return/*)
            say "The iPod hasn't come back. If its screen shows RockWheel, the bootloader is"
            say "installed: choose Sync on it, or set Settings > Connections > USB to Sync. If"
            say "the screen is black, hold Menu and the centre button until the iPod restarts." ;;
        permission/*)
            say "RockWheel wasn't allowed to use the iPod's update mode. Nothing was changed." ;;
        wrong_image/*)
            say "The file to send isn't the one this installer expects. Nothing was changed." ;;
        *)  say "The iPod's update mode didn't finish." ;;
    esac
    return 1
}

# rwclassic watches for the iPod in update mode, sends the image once the iPod
# has been there 1.5 s (an image sent the moment it appears doesn't run) and
# watches it restart (C3); its lines say how far it is. As root on
# Linux, whose USB devices only root may open. Up to 3 tries in a run. It takes
# an iPod in update mode only after the classic's disk was seen and left in
# this run (C7): here, found and then ejected, which --seen tells it.
classic_dfu() {  # install|uninstall
    local image sha tries=0 line code outcome let_go
    case $1 in
        install)   image="$FILES/$BOOTLOADER" sha=$CLASSIC_INSTALL_SHA256
                   step "Installing the bootloader"
                   say "RockWheel's bootloader goes into the iPod's own memory, beside Apple's software." ;;
        uninstall) image="$FILES/$CLASSIC_UNINSTALL" sha=$CLASSIC_UNINSTALL_SHA256
                   step "The iPod's update mode" ;;
    esac
    would "put the iPod into its update mode and send ${image##*/}, with the steps for it" && return
    [ "$CLASSIC_SEEN" = 1 ] && [ "$CLASSIC_LEFT" = 1 ] \
        || die "The iPod wasn't found and ejected first. ${RESUME:-Nothing was changed.}"
    [ "$OS" = linux ] && classic_sudo "to use the iPod's update mode"
    while [ $tries -lt 3 ]; do
        tries=$((tries + 1))
        outcome="" code="" let_go=0 DFU_error=""
        while IFS= read -r line; do
            case "$line" in
                waiting=1)
                    dfu_steps ;;
                dfu=seen|release=1)
                    [ "$let_go" = 1 ] && continue
                    let_go=1
                    if [ "$1" = install ]; then
                        say "Let go of the buttons. Sending the bootloader."
                    else
                        say "Let go of the buttons. Sending the uninstaller."
                    fi ;;
                sent=1)
                    say "You'll hear a short high beep, then two beeps, low and high, and the iPod restarts." ;;
                left=1)
                    say "The iPod is restarting." ;;
                outcome=*)
                    outcome=${line#outcome=} ;;
                error=*)
                    DFU_error=${line#error=} ;;
                rwclassic-exit=*)
                    code=${line#rwclassic-exit=} ;;
            esac
        done < <(
            if [ "$OS" = linux ]; then
                sudo "$RWCLASSIC" dfu "--$1" "$image" --sha256 "$sha" --timeout 180 --seen 2>"$SCRATCH/err"
            else
                "$RWCLASSIC" dfu "--$1" "$image" --sha256 "$sha" --timeout 180 --seen 2>"$SCRATCH/err"
            fi
            printf '\nrwclassic-exit=%s\n' "$?")
        if [ "$code" = 0 ]; then
            case "$1/$outcome" in
                install/installed)
                    say ""
                    say "RockWheel's bootloader is installed."
                    return 0 ;;
                uninstall/removed)
                    say ""
                    say "RockWheel's bootloader is removed: the iPod starts Apple's software again."
                    return 0 ;;
            esac
        fi
        [ "$code" = 5 ] && [ -z "$outcome" ] && outcome=permission
        [ -z "$outcome" ] && classic_said DFU
        DFU_OUTCOME=$outcome
        dfu_failed "$outcome" "$1" || break
        [ $tries -lt 3 ] || break
        ask "Press Return to try again, or type q to stop:"
        [ "$REPLY" = "q" ] && break
    done
    case "$1/$DFU_OUTCOME" in
        install/no_return)
            die "Nothing more to do if the iPod shows RockWheel; otherwise run this again with --bootloader at the end." ;;
        uninstall/no_return)
            die "Nothing more to do if the iPod starts Apple's software; otherwise run this again with --uninstall at the end." ;;
        install/*)
            [ "$NO_RESUME" = 1 ] && die "RockWheel's bootloader isn't installed."
            die "RockWheel's bootloader isn't installed.${RESUME:+ $RESUME}" ;;
        uninstall/*)
            die "RockWheel's bootloader wasn't removed." ;;
    esac
}

# After the update mode, the iPod back as a disk is let go of too, once the
# computer has it again
classic_eject_again() {
    local out="" i=0
    [ "$DRY_RUN" = 1 ] && return
    until out=$("$RWCLASSIC" find 2>/dev/null); do
        i=$((i + 1))
        [ $i -lt 10 ] || return 0
        sleep 1
    done
    classic_values FIND "$out"
    DISK=${FIND_disk#/dev/}
    CLASSIC_MOUNT=$FIND_mount
    classic_disk_ok && classic_eject
}

# The classic's uninstall image, from the release or --from, checked
fetch_uninstaller() {
    local f=$CLASSIC_UNINSTALL
    if [ -z "$FROM" ]; then
        listed SHA256SUMS "$f" \
            || die "$f isn't in this release's SHA256SUMS: this release may have no RockWheel for the iPod classic."
        say "    $f"
        fetch "$f"
        case $? in
            0) ;;
            2) die "Couldn't download $f from $RELEASE_URL: this release may have no RockWheel for the iPod classic." ;;
            *) die "Couldn't download $f from $RELEASE_URL" ;;
        esac
        check_sum SHA256SUMS "$f" || die "The download is damaged: its checksums don't match."
    fi
    [ -f "$FILES/$f" ] || die "$f is missing from $FILES"
    from_sum SHA256SUMS "$f"
    [ "$(shasum -a 256 "$FILES/$f" | cut -d' ' -f1)" = "$CLASSIC_UNINSTALL_SHA256" ] \
        || die "$f isn't the file this installer expects."
}

classic_uninstall() {
    fetch_uninstaller
    step "Removing the bootloader"
    ask "The iPod will start Apple's software again. Your music stays. Type yes to go on:"
    [ "$REPLY" = "yes" ] || die "Stopped. Nothing was changed."
    classic_eject dfu
    classic_dfu uninstall
    classic_eject_again
    [ "$DRY_RUN" = 1 ] && { step "Dry run finished. Nothing was changed."; return; }
    case $OS in
        mac)   say "Done. The .rockbox folder is still on the iPod and can be deleted from Finder." ;;
        linux) say "Done. The .rockbox folder is still on the iPod and can be deleted in your file manager." ;;
    esac
}

# The run on an iPod classic, by its view and layout and what its volume has
# (C1): files only for an update; a first install also puts Apple's
# description in place where Apple's disk mode gives it, and the bootloader in
# through the update mode, after the files
classic_main() {
    local erase=0 dfu=0 q
    CLASSIC=1
    MODEL_NAME="iPod classic" TARGET=ipod6g MODEL_FILES=$CLASSIC_FILES
    BOOTLOADER_SHA256=$CLASSIC_INSTALL_SHA256
    case $OS in
        mac)   RESTORE_IN="Finder" ;;
        linux) RESTORE_IN="Finder on a Mac or iTunes on Windows" ;;
    esac
    SCRATCH=$(mktemp -d "${TMPDIR:-/tmp}/rockwheel-classic.XXXXXX") || die "Couldn't make a temporary folder."
    fetch_rwclassic
    step "Looking for the iPod"
    classic_find
    say "Found /dev/$DISK."
    if [ "$FIND_view" = window ]; then
        say "Model: iPod classic, in Apple's disk mode."
    else
        say "Model: iPod classic."
    fi
    classic_fat_mount

    if [ "$UNINSTALL" = 1 ]; then
        classic_uninstall
        return
    fi
    if [ "$CLASSIC_MOUNT_TRY" = would ]; then
        say "    What else it would do depends on what the iPod's music volume holds,"
        say "    which RockWheel reads once the volume is mounted for you."
        step "Dry run finished. Nothing was changed."
        return
    fi
    classic_need_usable
    if [ "$FOLDERS" = 1 ]; then
        put_folders
        return
    fi

    # §1.4's table (C1): erase, and dfu 1, ask or 0. A bootloader the report
    # names as ours proves itself only where RockWheel runs (P); in Apple's
    # disk mode the report may be older than an Update in Finder, so the DFU is
    # still offered there for any other
    case "$FIND_view/$FIND_layout/$FIND_content" in
        window/mac/*|window/misplaced_fat/*|window/unfinished/*)
            erase=1 dfu=1 ;;
        window/apple_fat/none)
            dfu=1 ;;
        window/apple_fat/rockwheel|physical/physical/rockwheel)
            classic_ours || dfu=ask ;;
        window/apple_fat/rockbox)
            dfu=ask ;;
        physical/physical/rockbox)
            dfu=1 ;;
        physical/physical/none|physical/physical/other_model|window/apple_fat/other_model)
            classic_ours || dfu=1 ;;
        window/apple_fat/no_volume|physical/physical/no_volume)
            [ -z "$CLASSIC_MOUNT" ] \
                || die "RockWheel can't read the iPod's music volume. Unplug the iPod, connect it again and run this again. Nothing was changed."
            [ "$FIND_view" = window ] \
                && die "The iPod's music volume isn't mounted. Unplug the iPod, connect it again and run this again. Nothing was changed."
            [ "$CLASSIC_MOUNT_TRY" = failed ] \
                && die "RockWheel couldn't mount the iPod's music volume. Mount it in your file manager, then run this again. Nothing was changed."
            die "This iPod's music volume can't be used, and RockWheel formats it only in Apple's disk mode. Turn the iPod off (hold Play). Turn it on and at once hold Select and Play until the disk mode screen appears. Then connect it and run this again. Nothing was changed." ;;
        *)  die "This iPod's disk isn't laid out the way Apple or RockWheel lays it out, so RockWheel leaves it alone. Restore it in $RESTORE_IN: that erases it. Then run this again. Nothing was changed." ;;
    esac
    [ "$REINSTALL" = 1 ] && dfu=1
    # before the question, so that nobody answers it and is then refused a name
    fetch_model
    check_game_list
    if [ "$dfu" = ask ]; then
        say ""
        if [ "$FIND_content" = rockbox ]; then
            say "Rockbox is on this iPod. RockWheel's bootloader can replace Rockbox's: it starts"
            say "quietly, and Hold starts Apple's software."
            q="Replace it, through the iPod's update mode, after the files? [y/N]"
        elif [ "$FIND_bootloader_role" = replaced ] && [ "$FIND_view" = window ]; then
            say "When RockWheel last started on this iPod, it found a bootloader that isn't its"
            say "own. If the iPod still starts with that one, put RockWheel's in its place."
            q="Install RockWheel's bootloader in its place, through the iPod's update mode, after the files? [y/N]"
        elif [ "$FIND_bootloader_role" = replaced ]; then
            say "This iPod starts with a bootloader that isn't RockWheel's."
            q="Install RockWheel's bootloader in its place, through the iPod's update mode, after the files? [y/N]"
        else
            say "RockWheel can't tell which bootloader this iPod starts with."
            q="Install RockWheel's bootloader, through the iPod's update mode, after the files? [y/N]"
        fi
        if [ "$DRY_RUN" = 1 ]; then
            say "    Would ask: $q"
            dfu=1
        else
            ask "$q"
            case "$REPLY" in [yY]|[yY][eE][sS]) dfu=1 ;; *) dfu=0 ;; esac
        fi
    fi

    # Apple's description, and its version before a bootloader goes in; an
    # update asks for no password just for it where it is already whole
    if [ "$FIND_view" = window ]; then
        if [ "$erase" = 1 ] || [ "$dfu" = 1 ]; then
            classic_describe gate
        elif [ "$OS" = mac ] || ! description_whole "$CLASSIC_MOUNT/iPod_Control/Device/SysInfoExtended"; then
            classic_describe
        fi
    fi
    FRESH=0
    if [ "$erase" = 1 ]; then
        classic_convert
        FRESH=1
        [ "$DRY_RUN" = 1 ] && CLASSIC_MOUNT=""
    fi
    [ "$FIND_view" = window ] && put_description
    ensure_room

    if [ "$dfu" = 0 ]; then
        say ""
        if [ "$FIND_content" = rockbox ]; then
            say "This only updates the files. Rockbox's bootloader, if the iPod has it, starts"
            say "RockWheel. If the iPod starts Apple's software instead, run this again with"
            say "--bootloader at the end."
        elif [ "$FIND_view" = window ]; then
            say "This updates the firmware files. If the iPod then starts Apple's software, run"
            say "this again with --bootloader at the end: that puts RockWheel's bootloader in."
        elif classic_ours; then
            say "The bootloader is already installed, so this only updates the firmware files."
        else
            say "This only updates the firmware files. To put RockWheel's bootloader in later,"
            say "run this again with --bootloader at the end."
        fi
        [ "$FIND_content" = rockbox ] || [ "$ASIDE" = 1 ] \
            || say "Settings, the library and play counts on the iPod are kept."
    elif [ "$FIND_content" = rockbox ]; then
        say ""
        say "RockWheel's bootloader replaces Rockbox's: it starts quietly, and Hold starts"
        say "Apple's software."
    fi
    copy_firmware
    copy_games
    if [ "$dfu" = 1 ]; then
        RESUME="RockWheel's files are on the iPod: to finish, run this again with --bootloader at the end."
        classic_eject dfu
        classic_dfu install
        classic_eject_again
    else
        classic_eject
    fi

    if [ "$DRY_RUN" = 1 ]; then
        step "Dry run finished. Nothing was changed."
        return
    fi
    step "Done"
    if [ "$FRESH" = 1 ] || [ "$dfu" = 1 ]; then
        # after the update mode the iPod has restarted into RockWheel by itself
        if [ "$dfu" = 1 ]; then
            say "1. Unplug the iPod."
        else
            say "1. Unplug the iPod. If it doesn't restart by itself, hold Menu and Select until it does."
        fi
        case $OS in
            mac)   say "2. Connect it again. It appears in Finder as an iPod: sync your music from there."
                   say "   Don't choose Update or Restore in Finder: Update removes RockWheel's"
                   say "   bootloader, and Restore erases the iPod." ;;
            linux) say "2. Connect it again and put your music on it: copy the files to it in your file"
                   say "   manager, or sync it with your music app." ;;
        esac
        say "3. Unplug it. The library comes in while the progress bar runs."
        say ""
        say "To start the stock firmware instead, turn the Hold switch on while it boots."
    else
        say "Unplug the iPod. If it doesn't restart by itself, hold Menu and Select until it does."
    fi
}

step "RockWheel for iPod Video, iPod photo and iPod classic"
[ "$DRY_RUN" = 1 ] && say "This is a dry run: nothing on the iPod is changed."
say "People run it on iPods with flash cards, SD card adapters and the original hard"
say "drive. Details are in the advanced guide, docs/advanced.md."

[ "$FOLDERS" = 1 ] && [ "$OS" = linux ] && die "Playlist folders come from Music on a Mac or from iTunes on Windows."
# The classic before ipodpatcher, and again once an iPod has been found
if classic_connected; then
    classic_main
    exit 0
fi
[ "$REINSTALL" = 1 ] && die "--bootloader is for an iPod classic, and none is connected. Connect it, then run this again."

if [ "$FOLDERS" = 1 ]; then
    step "Looking for the iPod"
    find_ipod
    classic_connected && { classic_main; exit 0; }
    put_folders
    exit 0
fi

case $OS in
    mac)   fetch_patcher ;;
    linux) fetch_patcher_linux ;;
esac

step "Looking for the iPod"
case $OS in
    mac)   find_ipod ;;
    linux) find_ipod_linux ;;
esac
classic_connected && { classic_main; exit 0; }
say "Found /dev/$DISK."
case $OS in
    mac)   say "macOS will ask for your password, to read and write the iPod's disk directly."
           sudo -v || die "No permission to reach the disk." ;;
    linux) sudo_linux ;;
esac
read_ipod
say "Model: $MODEL, $KIND."
choose_model

if [ "$UNINSTALL" = 1 ]; then
    [ "$HAS_BOOTLOADER" = 1 ] || die "No bootloader is installed on this iPod."
    step "Removing the bootloader"
    ask "The iPod will start its stock firmware again. Type yes to go on:"
    [ "$REPLY" = "yes" ] || die "Stopped. Nothing was changed."
    backup_firmware
    if ! would "remove the bootloader"; then
        same_ipod
        case $OS in
            mac)   diskutil unmountDisk "/dev/$DISK" >/dev/null 2>&1 ;;
            linux) unmount_linux ;;
        esac
        CHANGED=1
        SAID=$(sudo "$PATCHER" "/dev/$DISK" --delete-bootloader 2>&1) \
            || { patcher_said "$SAID"; die "Removing the bootloader failed."; }
        [ "$OS" = linux ] && settle_linux
        # ipodpatcher answers 0 also when it couldn't remove it
        INFO=$(sudo "$PATCHER" "/dev/$DISK" --list 2>&1) || { patcher_said "$INFO"; die "Removing the bootloader failed."; }
        case "$INFO" in *"Third-party bootloader"*) patcher_said "$SAID"; die "Removing the bootloader failed." ;; esac
    fi
    case $OS in
        mac)   eject_ipod
               say "Done. The .rockbox folder is still on the iPod and can be deleted from Finder." ;;
        linux) eject_ipod_linux
               say "Done. The .rockbox folder is still on the iPod and can be deleted in your file manager." ;;
    esac
    exit 0
fi

# Linux neither converts nor formats: mkfs.fat can't lay the file system out
# as newfs_msdos does (format_data). A Mac-formatted iPod or a music partition
# without FAT32 is turned away before the files are downloaded.
if [ "$OS" = linux ]; then
    [ "$KIND" = macpod ] \
        && die "This iPod is Mac-formatted, and RockWheel needs FAT32, which this installer can't convert it to on Linux. Convert it with RockWheel on a Mac, or restore it in iTunes on a Windows PC, then run this again. Nothing was changed."
    [ "$(lsblk -n -o FSTYPE "/dev/$(part_linux)" 2>/dev/null)" = vfat ] \
        || die "The iPod's music partition has no FAT32 file system, and this installer doesn't format it on Linux. Restore the iPod in iTunes on a Windows PC, or run this on a Mac, then run this again. Nothing was changed."
fi

fetch_model
check_game_list

# The bootloader to write: none there yet, or (the photo) Rockbox's v4.0 in place
# of RockWheel's. Apple's last firmware is checked first, before anything changes:
# a Mac-formatted iPod's before it is erased.
read_directory
WRITE_BOOTLOADER=0
if [ "$HAS_BOOTLOADER" = 0 ]; then
    WRITE_BOOTLOADER=1
elif [ "$TARGET" = ipodcolor ] && [ "$BOOT_SHA256" = "$PHOTO_REPLACED" ]; then
    WRITE_BOOTLOADER=1
fi
[ "$WRITE_BOOTLOADER" = 1 ] && check_apple_firmware

FORMAT_NEEDED=0
FRESH=0
if [ "$KIND" = "macpod" ]; then
    say ""
    say "This iPod is Mac-formatted, and RockWheel needs FAT32."
    say "CONVERTING ERASES EVERYTHING ON THE IPOD: music, photos and anything else you"
    say "keep on it. When RockWheel is installed, a sync from Finder brings back what's"
    say "in your Music library; plays and ratings not yet synced to the Mac are lost, so"
    say "sync once first."
    [ "$DRY_RUN" = 1 ] || confirm_erase
    convert_to_fat32
    FORMAT_NEEDED=1
    FRESH=1
elif [ "$OS" = mac ]; then
    # mounted, it has a file system, and FAT32 is what a "winpod" has
    case "$(disk_value FilesystemType "${DISK}s2")/$(disk_value Content "${DISK}s2")/$(disk_value MountPoint "${DISK}s2")" in
        msdos*|MSDOS*|*/*[fF][aA][tT]*|*/*/?*) ;;
        *)  say ""
            say "The iPod's music partition has no FAT32 file system."
            say "FORMATTING ERASES EVERYTHING IN IT."
            [ "$DRY_RUN" = 1 ] || confirm_erase
            FORMAT_NEEDED=1
            FRESH=1 ;;
    esac
fi

[ "$FORMAT_NEEDED" = 1 ] && format_data
ensure_room

if [ "$WRITE_BOOTLOADER" = 0 ]; then
    say ""
    say "The bootloader is already installed, so this only updates the firmware files."
    [ "$ASIDE" = 1 ] || say "Settings, the library and play counts on the iPod are kept."
else
    if [ "$HAS_BOOTLOADER" = 1 ]; then
        say ""
        say "Rockbox's bootloader v4.0 is on this iPod photo: RockWheel's takes its place."
    fi
    add_bootloader
fi
copy_firmware
copy_games
case $OS in
    mac)   eject_ipod ;;
    linux) eject_ipod_linux ;;
esac

if [ "$DRY_RUN" = 1 ]; then
    step "Dry run finished. Nothing was changed."
    exit 0
fi

step "Done"
if [ "$FRESH" = 1 ] || [ "$WRITE_BOOTLOADER" = 1 ]; then
    say "1. Unplug the iPod. If it doesn't restart by itself, hold Menu and Select until it does."
    case $OS in
        mac)   say "2. Connect it again. It appears in Finder as an iPod: sync your music from there."
               say "   Don't choose Restore in Finder. That erases the iPod and removes RockWheel." ;;
        linux) say "2. Connect it again and put your music on it: copy the files to it in your file"
               say "   manager, or sync it with your music app." ;;
    esac
    say "3. Unplug it. The library comes in while the progress bar runs."
    say ""
    if [ "$TARGET" = ipodcolor ]; then
        say "To start the stock firmware instead, turn the Hold switch on while it boots."
    else
        say "To start the stock firmware instead, for video, turn the Hold switch on while it boots."
    fi
else
    say "Unplug the iPod. If it doesn't restart by itself, hold Menu and Select until it does."
fi
