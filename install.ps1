<#
Installs or updates RockWheel on an iPod Video (5th or 5.5th generation), an
iPod photo or an iPod classic from Windows.

    irm https://raw.githubusercontent.com/ssarkisy/RockWheel/main/install.ps1 | iex

Options, after a download of this script, in PowerShell:

    powershell -ExecutionPolicy Bypass -File .\install.ps1 [options]

    -DryRun      look at the iPod and say what would be done, changing nothing
    -From DIR    take the files from DIR instead of downloading them
    -Uninstall   remove the bootloader, so the iPod starts its stock firmware
    -Backup DIR  save the backup of the firmware partition, made before a
                 bootloader is written or removed, in DIR (Video and photo)
    -Bootloader  (iPod classic) install RockWheel's bootloader again, as after an
                 Update in iTunes removed it
    -Folders     put your playlist folders from iTunes on the iPod, for them to
                 show there after the next sync
    -Games       add Rockbox's games to Extras > Games without asking
    -GameList sudoku,2048
                 add only these of the games, by their files' names, and take
                 the others off; each update keeps the same choice
    -NoGames     take those games off the iPod, and don't ask about them again
    -Drive E:    the iPod to use, when more than one is connected

It changes nothing without asking, unless all it has to do is update the firmware
files, and the games if you added them. Windows asks for an administrator's
permission only to reach the iPod's disk directly, for the bootloader, and on
an iPod classic for its update mode too. A Mac-formatted iPod Video or photo
has to be restored in iTunes on this PC first; a Mac-formatted iPod classic is
erased here, only after you type ERASE. Before it writes or removes an iPod
Video's or photo's bootloader, it saves the iPod's firmware partition on this
PC, beside the RockWheel app's backups.

Written for Windows PowerShell 5.1, which every Windows 10 and 11 has.
#>
param(
    [switch]$DryRun,
    [string]$From = '',
    [switch]$Uninstall,
    [switch]$Bootloader,
    [switch]$Folders,
    [switch]$Games,
    [string[]]$GameList = @(),
    [switch]$NoGames,
    [string]$Drive = '',
    [string]$Backup = ''
)

$Repo = 'ssarkisy/RockWheel'
$ReleaseUrl = "https://github.com/$Repo/releases/latest/download"
# Each model's files in a release, and the bootloader this installer writes on
# it, by its SHA-256 (the app's table, core/src/bootloaders.rs, has the same).
# Apple's last firmware for it is the low byte of the main firmware's version:
# RockWheel's bootloader needs it (on the photo's 1.0 it hung on Apple's logo).
$Models = @{
    # Rockbox's own bootloader, the one Rockbox Utility installs
    Video = [pscustomobject]@{
        Name = 'iPod Video'; Target = 'ipodvideo'; BootName = 'the Rockbox bootloader'
        Firmware = 'rockbox.zip'; Bootloader = 'bootloader-ipodvideo.ipod'; Games = 'rockbox-games.zip'
        BootloaderSha256 = '19dfa0e930689f5afdeaae18f4c56b472cbed9c6c3a7039bb32b646d8040298f'
        Apple = 0x12; AppleName = '1.3'
    }
    # RockWheel's rw-bl2. Rockbox's v4.0 for it can't read a fragmented
    # rockbox.ipod, so an iPod photo with v4.0 gets rw-bl2 in its place.
    Photo = [pscustomobject]@{
        Name = 'iPod photo'; Target = 'ipodcolor'; BootName = "RockWheel's bootloader"
        Firmware = 'rockbox-ipodcolor.zip'; Bootloader = 'bootloader-ipodcolor.ipod'; Games = 'rockbox-games-ipodcolor.zip'
        BootloaderSha256 = 'ff9f7be5a7c85832443ef188e8655de82249c84bf9c1f1202f9bdc8b01f4e1cc'
        Apple = 0x13; AppleName = '1.2.1'
    }
}
# The classic: its bootloader goes into the iPod's own memory through its update
# mode (DFU), as mks5lboot's images of the release's bootloader-ipod6g.ipod; the
# uninstall image holds no bootloader. By their SHA-256, as the app has them.
$Classic = [pscustomobject]@{
    Name = 'iPod classic'; Target = 'ipod6g'
    Firmware = 'rockbox-ipod6g.zip'; Bootloader = 'bootloader-ipod6g-install.dfu'; Games = 'rockbox-games-ipod6g.zip'
    BootloaderSha256 = '3846fa79500b7bf97c494988cb7c1e5b5f1d1968b126c3d8bed69f8f18211bb2'
    Uninstaller = 'bootloader-ipod6g-uninstall.dfu'
    UninstallerSha256 = '203e836412b71d3a16b3b57a5bf7ef034a0f5dcae1ca193685b8bfee33868a3a'
}
# What a bootloader on the photo is, by the SHA-256 of its bytes on the iPod:
# v4.0 is replaced; RockWheel's own and any other are kept. Only one of
# v4.0's length can be v4.0, so only such a one is read.
$PhotoReplaced = '5c47d85d9d0346fcbb17ac2847ca5d97c1ef0cea055b6d1fd9778135be8aba6f'
$PhotoReplacedLength = 49988
# What RockWheel's firmware leaves in .rockbox, by which it is told from
# another (Get-RockWheelSign): the line its rockbox-info.txt has since 3.0, the
# file every release before 3.0 has, and its own files plain Rockbox never writes
$Distribution = 'RockWheel'
$Marker = '.rockbox/wps/iClassic-Square/About Backdrop.bmp'
$RockWheelState = @('.rockbox/health.log', '.rockbox/itunesdb_ids.dat')
# The games' folder on the iPod, and the extra games that releases had once
# and have no more, each with its files in that folder ('name' = @('name.rock')):
# each run takes them off the iPod and out of the choice (the app's table,
# core/src/games.rs, has the same)
$GamesDir = '.rockbox/rocks/games'
$FormerGames = @{}

$script:Work = ''
$script:Files = ''
$script:Patcher = ''
$script:Model = $null
# another firmware's .rockbox goes aside once agreed to, by this name (Confirm-Aside)
$script:Aside = $false
$script:Old = ''
# the classic's program, its own temporary folder, and what a run that stops
# after its files says to finish it
$script:RwClassic = ''
$script:Scratch = ''
$script:Resume = ''
# the classic's disk found, and then ejected, in this run: rwclassic dfu --seen
$script:ClassicSeen = $false
$script:ClassicLeft = $false
# the iPod's own description written in this run (Put-Description, Get-Unchanged)
$script:DescriptionPut = $false

function Say([string]$Text) { Write-Host $Text }
function Step([string]$Text) { Write-Host ''; Write-Host "==> $Text" }
# errors end the run without closing the window, as "irm | iex" runs in the
# user's own PowerShell
function Die([string]$Text) { throw [System.Exception]::new($Text) }

# Whatever writes is skipped in a dry run, and says what it would have done
# a path inside the iPod, from the / of a zip's names
function Get-IPodPath([string]$Root, [string]$Name) {
    $sep = [IO.Path]::DirectorySeparatorChar
    return [IO.Path]::Combine($Root, $Name.Replace('/', $sep).Replace('\', $sep))
}

function Would([string]$Text) {
    if ($DryRun) {
        Say "    Would $Text"
        return $true
    }
    return $false
}

# --- the files ---------------------------------------------------------------

# a file of the release; -Missing is added to the error when the release
# hasn't it (404), not when the download itself failed
function Get-Release([string]$Name, [switch]$Optional, [string]$Missing = '') {
    $out = Join-Path $script:Files $Name
    # Windows PowerShell 5.1 offers older TLS first, and its progress bar
    # makes a download many times slower
    [Net.ServicePointManager]::SecurityProtocol = `
        [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $ProgressPreference = 'SilentlyContinue'
    try {
        Invoke-WebRequest -UseBasicParsing -Uri "$ReleaseUrl/$Name" -OutFile $out
        return $true
    } catch {
        $code = 0
        try { $code = [int]$_.Exception.Response.StatusCode } catch { $code = 0 }
        Remove-Item -LiteralPath $out -ErrorAction SilentlyContinue
        if ($Optional) { return $false }
        if ($code -eq 404) { Die "Couldn't download $Name from $ReleaseUrl$Missing" }
        Die "Couldn't download $Name from $ReleaseUrl"
    }
}

# a list of checksums, as shasum -c reads it: the checksum by the name
function Get-Sums([string]$SumsName) {
    $sums = @{}
    foreach ($line in Get-Content -LiteralPath (Join-Path $script:Files $SumsName)) {
        if ($line -match '^([0-9a-fA-F]{64})\s+\*?(.+)$') {
            $sums[$Matches[2].Trim()] = $Matches[1].ToLowerInvariant()
        }
    }
    return $sums
}

# each of the files against its line in a list of checksums
function Test-Sums([string]$SumsName, [string[]]$Names) {
    $sums = Get-Sums $SumsName
    foreach ($n in $Names) {
        $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $script:Files $n)).Hash.ToLowerInvariant()
        if (-not $sums.ContainsKey($n) -or $sums[$n] -ne $hash) {
            Die "The download is damaged: its checksums don't match."
        }
    }
}

# A -From folder's file, by the folder's checksum file when it lists the file,
# as a release's files downloaded together do; a file the folder has no
# checksum for is taken as it is
function Test-FromSum([string]$SumsName, [string]$Name) {
    if (-not $From -or -not (Test-Path -LiteralPath (Join-Path $script:Files $SumsName) -PathType Leaf)) { return }
    $sums = Get-Sums $SumsName
    if (-not $sums.ContainsKey($Name)) { return }
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $script:Files $Name)).Hash.ToLowerInvariant()
    if ($sums[$Name] -ne $hash) { Die "$Name in $From doesn't match the folder's $SumsName. Nothing was changed." }
}

# ipodpatcher.exe first, which reads the iPod's model: the rest of the files
# are that model's (Get-ModelFiles)
function Get-Patcher {
    Step 'Getting the files'
    if ($From) {
        $script:Files = (Resolve-Path -LiteralPath $From).Path
    } else {
        $script:Files = $script:Work
        foreach ($f in @('ipodpatcher.exe', 'SHA256SUMS-windows', 'SHA256SUMS')) {
            Say "    $f"
            Get-Release $f | Out-Null
        }
        Test-Sums 'SHA256SUMS-windows' @('ipodpatcher.exe')
    }
    if (-not (Test-Path -LiteralPath (Join-Path $script:Files 'ipodpatcher.exe'))) { Die "ipodpatcher.exe is missing from $($script:Files)" }
    Test-FromSum 'SHA256SUMS-windows' 'ipodpatcher.exe'
    $script:Patcher = Join-Path $script:Files 'ipodpatcher.exe'
}

# The text of a file in a zip; '' when it hasn't that file or isn't a zip
function Get-ZipText([string]$Zip, [string]$Name) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    try { $z = [IO.Compression.ZipFile]::OpenRead($Zip) } catch { return '' }
    try {
        $e = $z.GetEntry($Name)
        if (-not $e) { return '' }
        $r = New-Object IO.StreamReader ($e.Open())
        try { return $r.ReadToEnd() } finally { $r.Dispose() }
    } catch {
        return ''
    } finally {
        $z.Dispose()
    }
}

# The model's firmware, bootloader and games, each by its line in the
# checksum files: a release lists both models' files, and only this model's
# are downloaded. The games have a checksum file of their own; a release
# without them is only asked nothing about them.
function Get-ModelFiles {
    $m = $script:Model
    if (-not $From) {
        Step "Getting RockWheel for the $($m.Name)"
        $missing = ": this release may have no RockWheel for the $($m.Name)."
        $listed = Get-Sums 'SHA256SUMS'
        foreach ($f in @($m.Firmware, $m.Bootloader)) {
            if (-not $listed.ContainsKey($f)) { Die "$f isn't in this release's SHA256SUMS$missing" }
            Say "    $f"
            Get-Release $f -Missing $missing | Out-Null
            Test-Sums 'SHA256SUMS' @($f)
        }
        if ((Get-Release $m.Games -Optional) -and (Get-Release 'SHA256SUMS-games' -Optional)) {
            Say "    $($m.Games)"
            Test-Sums 'SHA256SUMS-games' @($m.Games)
        } else {
            Remove-Item -LiteralPath (Join-Path $script:Files $m.Games) -ErrorAction SilentlyContinue
        }
    }
    foreach ($f in @($m.Firmware, $m.Bootloader)) {
        if (-not (Test-Path -LiteralPath (Join-Path $script:Files $f))) { Die "$f is missing from $($script:Files)" }
        Test-FromSum 'SHA256SUMS' $f
    }
    if (Test-Path -LiteralPath (Join-Path $script:Files $m.Games)) { Test-FromSum 'SHA256SUMS-games' $m.Games }
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $script:Files $m.Bootloader)).Hash.ToLowerInvariant()
    if ($hash -ne $m.BootloaderSha256) { Die "$($m.Bootloader) isn't the bootloader this installer expects." }
    # the firmware's own word on the player it is for
    $info = Get-ZipText (Join-Path $script:Files $m.Firmware) '.rockbox/rockbox-info.txt'
    if ($info -notmatch "(?m)^Target: $($m.Target)\r?$") { Die "$($m.Firmware) isn't RockWheel for the $($m.Name)." }
}

# --- the iPod ----------------------------------------------------------------

# the iPod's FAT32 partition, as a drive letter, or $null
function Get-IPodVolume($Disk) {
    foreach ($p in Get-CimAssociatedInstance -InputObject $Disk -ResultClassName Win32_DiskPartition) {
        foreach ($v in Get-CimAssociatedInstance -InputObject $p -ResultClassName Win32_LogicalDisk) {
            if ($v.FileSystem -eq 'FAT32') { return $v.DeviceID }
        }
    }
    return $null
}

# The iPod's disk as it was found, to check it again before each elevated run
# of ipodpatcher (Test-SameIPod): Windows gives a disk's number to the next
# disk that comes once the iPod is gone, and a download or a question can take
# minutes. By its Plug and Play ID, which names the USB device by its own
# serial number (an iPod's FireWire GUID), the serial number the disk reports
# and its size; '' when it has no ID.
$script:DiskId = ''
function Get-DiskId($Disk) {
    if (-not $Disk -or -not $Disk.PNPDeviceID) { return '' }
    return "$($Disk.PNPDeviceID)|$($Disk.SerialNumber)|$($Disk.Size)"
}

function Read-DiskId([int]$DiskNumber) {
    try {
        $d = @(Get-CimInstance Win32_DiskDrive -Filter "Index=$DiskNumber" -ErrorAction Stop)
    } catch {
        return ''
    }
    if ($d.Count -ne 1) { return '' }
    return Get-DiskId $d[0]
}

# The disk is still the iPod found at the start. A read that fails or differs
# is taken again a second later, as a disk can be slow to answer right after a
# write. Checked before each elevated run of ipodpatcher (Invoke-Patcher); a
# write to the disk and the reads that check it share a run's last one, so a
# stop here comes before anything was changed.
function Test-SameIPod([int]$DiskNumber) {
    $id = ''
    for ($try = 0; $try -lt 2; $try++) {
        if ($try) { Start-Sleep -Seconds 1 }
        $id = Read-DiskId $DiskNumber
        if ($script:DiskId -and $id -eq $script:DiskId) { return }
    }
    if (-not $script:DiskId -or -not $id) {
        Die "Couldn't read the serial number and size of PhysicalDrive$DiskNumber, twice, to check that it is still the iPod found at the start: it may have been unplugged. Connect the iPod again and run this again. Nothing was changed."
    }
    Die "PhysicalDrive$DiskNumber isn't the iPod found at the start any more. Connect the iPod again and run this again. Nothing was changed."
}

function Find-IPod {
    while ($true) {
        $disks = @(Get-CimInstance Win32_DiskDrive | Where-Object {
            $_.Model -match 'iPod' -or $_.PNPDeviceID -match 'PROD_IPOD'
        })
        if ($Drive) {
            $letter = $Drive.TrimEnd('\').ToUpperInvariant()
            if ($letter.Length -eq 1) { $letter += ':' }
            $disks = @($disks | Where-Object { (Get-IPodVolume $_) -eq $letter })
            if ($disks.Count -eq 0) { Die "$Drive isn't an iPod." }
        }
        if ($disks.Count -eq 1) {
            $script:DiskId = Get-DiskId $disks[0]
            return $disks[0]
        }
        if ($disks.Count -gt 1) {
            Die 'More than one iPod is connected. Leave only the one to install on, or give it with -Drive E:.'
        }
        Say 'No iPod found. Connect it with its cable. On the stock firmware it should show up'
        Say 'in File Explorer as a drive; if it does not, turn on "Enable disk use" for it in iTunes first.'
        $r = Read-Host 'Press Enter to look again, or type q to stop'
        if ($r -eq 'q') { Die 'Stopped. Nothing was changed.' }
    }
}

# ipodpatcher.exe reaches the disk directly, which takes an administrator: its
# runs go in one command line that Windows asks permission for once, one after
# the other while each succeeds. cmd.exe writes what they print to a file as it
# is: ipodpatcher prints to stderr, which PowerShell 5.1 would wrap as errors,
# and break its lines.
function Invoke-Patcher([int]$DiskNumber, [string[][]]$Runs) {
    Test-SameIPod $DiskNumber
    $out = Join-Path $script:Work 'ipodpatcher.txt'
    Remove-Item -LiteralPath $out -ErrorAction SilentlyContinue
    $cmds = foreach ($run in $Runs) {
        $a = ($run | ForEach-Object { '"' + $_ + '"' }) -join ' '
        '"' + $script:Patcher + '" ' + $DiskNumber + ' ' + $a + ' >> "' + $out + '" 2>&1'
    }
    # cmd /c takes away the first and the last quote of what follows it
    $line = '/d /c "' + ($cmds -join ' && ') + '"'
    try {
        $p = Start-Process -FilePath 'cmd.exe' -ArgumentList $line -Verb RunAs -Wait -PassThru -WindowStyle Hidden
    } catch {
        Die "Windows didn't give permission to reach the iPod's disk. Nothing was changed."
    }
    $text = ''
    if (Test-Path -LiteralPath $out) { $text = Get-Content -LiteralPath $out -Raw }
    return [pscustomobject]@{ ExitCode = $p.ExitCode; Output = $text }
}

# What ipodpatcher's --list says, -v adding the firmware partition's directory
# as it read it: the main firmware's version (Apple's, in its low byte)
function Read-IPod([int]$DiskNumber) {
    $r = Invoke-Patcher $DiskNumber @(, @('-v', '--list'))
    $model = ''
    $kind = ''
    if ($r.Output -match 'iPod model: (.*) \("([a-z]*pod)"\)') {
        $model = $Matches[1]
        $kind = $Matches[2]
    }
    if (-not $kind) {
        Say ($r.Output -split "`n" | Select-Object -Last 5 | Out-String)
        Die 'ipodpatcher.exe does not recognise this disk as an iPod. Close any File Explorer window on the iPod and run this again.'
    }
    $sector = 512
    if ($r.Output -match 'Sector size is (\d+) bytes') { $sector = [int]$Matches[1] }
    # its fields: id, devOffset, len, addr, entryOffset, chksum, vers, ...
    $version = $null
    if ($r.Output -match '(?m)^\d+ - OSOS((?:\s+0x[0-9a-fA-F]+){7})') {
        $version = [Convert]::ToUInt32(($Matches[1].Trim() -split '\s+')[6], 16)
    }
    $bootBytes = 0
    if ($r.Output -match 'Third-party bootloader - (\d+) bytes') { $bootBytes = [long]$Matches[1] }
    return [pscustomobject]@{
        Model = $model
        Kind = $kind
        HasBootloader = ($r.Output -match 'Third-party bootloader')
        BootloaderBytes = $bootBytes
        Version = $version
        SectorSize = $sector
    }
}

# What went wrong, as ipodpatcher said it: its [ERR] lines, or else its last ones
function Show-PatcherError([string]$Output) {
    $lines = @($Output -split '\r?\n' | Where-Object { $_ -match '^\[ERR\]' })
    if ($lines.Count -eq 0) { $lines = @($Output -split '\r?\n' | Where-Object { $_.Trim() } | Select-Object -Last 5) }
    Say ''
    foreach ($l in $lines) { Say "    $l" }
}

# What ipodpatcher's model is to this installer: its files, its target, its name
function Select-Model([string]$Name) {
    if ($Name -match 'Video') { return $Models.Video }
    if ($Name -match 'Photo/Color') { return $Models.Photo }
    Die "This isn't an iPod Video, an iPod photo or an iPod classic, the models RockWheel supports."
}

function Get-Sha256([byte[]]$Bytes, [int]$Offset = 0) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        return ([BitConverter]::ToString($sha.ComputeHash($Bytes, $Offset, $Bytes.Length - $Offset)) -replace '-', '').ToLowerInvariant()
    } finally {
        $sha.Dispose()
    }
}

# <count> bytes of a file from <at>, or a stop with <why>
function Read-Bytes($Stream, [long]$At, [long]$Count, [string]$Why) {
    $b = New-Object byte[] $Count
    $Stream.Position = $At
    $n = 0
    while ($n -lt $Count) {
        $k = $Stream.Read($b, $n, $Count - $n)
        if ($k -le 0) { Die $Why }
        $n += $k
    }
    return , $b
}

# The firmware partition's directory as ipodpatcher reads it, in the copy of
# the partition its --read-partition makes (deleted here, unless -Keep): the
# bootloader in the main firmware, by the SHA-256 of its bytes ('' for none)
function Get-BootloaderHash([string]$Copy, [int]$Sector, [string]$Why, [switch]$Keep) {
    if (-not (Test-Path -LiteralPath $Copy -PathType Leaf)) { Die $Why }
    $s = [IO.File]::OpenRead($Copy)
    try {
        $head = Read-Bytes $s 0 $Sector $Why
        if ([Text.Encoding]::ASCII.GetString($head, 0x100, 4) -ne ']ih[') { Die $Why }
        $dir = Read-Bytes $s ([long][BitConverter]::ToUInt32($head, 0x104) + 0x200) 400 $Why
        for ($i = 0; $i -lt 10; $i++) {
            $e = 40 * $i
            if ([Text.Encoding]::ASCII.GetString($dir, $e, 4) -ne '!ATA') { break }
            if ([Text.Encoding]::ASCII.GetString($dir, $e + 4, 4) -ne 'soso') { continue }
            $dev = [long][BitConverter]::ToUInt32($dir, $e + 12)
            $len = [long][BitConverter]::ToUInt32($dir, $e + 16)
            $entry = [long][BitConverter]::ToUInt32($dir, $e + 24)
            if ($entry -le 0 -or $len -le $entry) { return '' }
            # an image's data is a sector past the partition's start
            if ($Sector + $dev + $len -gt $s.Length) { Die $Why }
            return Get-Sha256 (Read-Bytes $s ($Sector + $dev + $entry) ($len - $entry) $Why)
        }
    } finally {
        $s.Dispose()
        if (-not $Keep) { Remove-Item -LiteralPath $Copy -ErrorAction SilentlyContinue }
    }
    Die $Why
}

# The whole firmware partition, Apple's firmware and any bootloader in it,
# read by ipodpatcher into the run's folder before anything is written: its
# path, which the backup takes (Backup-Firmware). ipodpatcher answers 0 also
# when it couldn't read it (its main.c), so only a run that says "Partition
# extracted to" and leaves a file that isn't empty counts; any other stops
# with <why>. An elevated run's status may not reach this one: an unknown
# status leaves it to those two.
$script:PartitionRead = ''
function Read-Partition([int]$DiskNumber, [string]$Why) {
    $copy = Join-Path $script:Work 'firmware-partition-before.bin'
    $r = Invoke-Patcher $DiskNumber @(, @('--read-partition', $copy))
    if (($null -ne $r.ExitCode -and $r.ExitCode -ne 0) -or $r.Output -notmatch 'Partition extracted to' -or
            -not (Test-Path -LiteralPath $copy -PathType Leaf) -or (Get-Item -LiteralPath $copy -Force).Length -eq 0) {
        Show-PatcherError $r.Output
        Remove-Item -LiteralPath $copy -ErrorAction SilentlyContinue
        Die $Why
    }
    $script:PartitionRead = $copy
    return $copy
}

# The bootloader on the iPod, by the SHA-256 of its bytes, from a read of the
# whole partition, which the backup takes if a bootloader is then written
function Read-Bootloader([int]$DiskNumber, [int]$Sector) {
    $why = "Couldn't read the iPod's firmware directory."
    return Get-BootloaderHash (Read-Partition $DiskNumber $why) $Sector $why -Keep
}

# The RockWheel app's folder for its backups of what a bootloader write
# changes, in its data folder: Tauri's app data folder for the release app's
# identifier, in the roaming AppData folder, and the app's prepare.rs BACKUPS.
# The app reads only its own entries there, folders that have a backup.json.
$AppId = 'io.github.ssarkisy.rockwheel-installer'
# The roaming AppData folder as the app finds it, Windows' known folder
function Get-AppData { return [Environment]::GetFolderPath('ApplicationData') }

function Get-BackupDir {
    if ($Backup) {
        try {
            return $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Backup)
        } catch {
            Die "Couldn't make the backup file in $Backup. To keep it elsewhere, run this again with -Backup and a folder. Nothing was changed."
        }
    }
    $data = Get-AppData
    if (-not $data) {
        Die "Couldn't find your AppData folder, for the backup of the firmware partition. To keep it elsewhere, run this again with -Backup and a folder. Nothing was changed."
    }
    return [IO.Path]::Combine($data, $AppId, 'bootloader-backups')
}

# What failed, in .NET's words, without PowerShell's wrapping of a method's
# exception
function Show-Why($Record) {
    $e = $Record.Exception
    if ($e.InnerException) { $e = $e.InnerException }
    Say "    $($e.Message)"
}

# The whole firmware partition, saved on this PC before ipodpatcher first
# writes or removes a bootloader in this run, with no question; a backup that
# fails stops the run before anything is written. This process makes the
# folder and the file, not the elevated one, so that they are the user's, and
# the file has its own name only once it is whole. ipodpatcher's
# --write-partition puts it back.
$script:BackedUp = $false
function Backup-Firmware([int]$DiskNumber) {
    if ($script:BackedUp) { return }
    $dir = Get-BackupDir
    $file = [IO.Path]::Combine($dir, (Get-Date -Format 'yyyyMMdd-HHmmss') + "-$($script:Model.Target)-firmware-partition.bin")
    if (Would 'back up the firmware partition to') {
        Say "    $file"
        $script:BackedUp = $true
        return
    }
    Say '    Backing up the firmware partition to'
    Say "    $file"
    $part = "$file.part"
    $out = $null
    try {
        try {
            [void][IO.Directory]::CreateDirectory($dir)
            if (Test-Path -LiteralPath $file) { throw "$file is there already." }
            $out = [IO.File]::Open($part, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
        } catch {
            Show-Why $_
            Die "Couldn't make the backup file in $dir. To keep it elsewhere, run this again with -Backup and a folder. Nothing was changed."
        }
        $copy = $script:PartitionRead
        if (-not $copy) {
            Say '    Windows will ask again, to read it from the iPod.'
            $copy = Read-Partition $DiskNumber 'Backing up the firmware partition failed. Nothing was changed.'
        }
        try {
            $src = [IO.File]::OpenRead($copy)
            try { $src.CopyTo($out) } finally { $src.Dispose() }
            $out.Dispose()
        } catch {
            Show-Why $_
            Die 'Backing up the firmware partition failed. Nothing was changed.'
        }
        try {
            [IO.File]::Move($part, $file)
        } catch {
            Show-Why $_
            Die "Couldn't name the backup file $file. Nothing was changed."
        }
    } finally {
        # only this run's own .part, which a finished backup no longer has
        if ($out) {
            $out.Dispose()
            Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
        }
    }
    $script:BackedUp = $true
    Say "    To put it back, run the release's ipodpatcher.exe as administrator:"
    Say '    .\ipodpatcher.exe --write-partition <that file>'
}

# RockWheel's bootloader needs Apple's last firmware for the iPod. Checked
# before a bootloader is written, not before an update of the files.
function Test-AppleFirmware($Version) {
    $m = $script:Model
    if ($null -eq $Version) { Die "Couldn't read the iPod's firmware directory." }
    $low = $Version -band 0xff
    if ($low -ge $m.Apple) { return }
    $has = '0x{0:x4}' -f $Version
    if ($m.Target -eq 'ipodcolor' -and $low -eq 0) { $has = '1.0' }
    Die "This iPod has Apple's software $has, and RockWheel needs $($m.AppleName). Select the iPod in iTunes and click Update on its Summary page, not Restore: Update keeps your music. Then run this again. Nothing was changed."
}

function Add-Bootloader([int]$DiskNumber, [int]$Sector) {
    $m = $script:Model
    Step 'Installing the bootloader'
    Backup-Firmware $DiskNumber
    if (Would "add $($m.BootName) to the firmware partition, keeping the stock firmware") { return }
    $file = Join-Path $script:Files $m.Bootloader
    $copy = Join-Path $script:Work 'firmware-partition.bin'
    $r = Invoke-Patcher $DiskNumber @(
        @('--add-bootloader', $file),
        @('--list'),
        @('--read-partition', $copy))
    # ipodpatcher answers 0 also when it couldn't write it; when it couldn't
    # reach the disk, it answers otherwise and goes no further
    if ($r.Output -match '--add-bootloader failed') {
        Show-PatcherError $r.Output
        Die 'Installing the bootloader failed.'
    }
    if ($r.ExitCode -ne 0 -and $r.Output -notmatch 'Third-party bootloader') {
        Show-PatcherError $r.Output
        Die 'Installing the bootloader failed. Close any File Explorer window on the iPod and run this again.'
    }
    if ($r.Output -notmatch 'Third-party bootloader') {
        Show-PatcherError $r.Output
        Die "The bootloader didn't end up on the iPod."
    }
    # the one written, by its bytes on the iPod (the file less its 8-byte header)
    $on = Get-BootloaderHash $copy $Sector ("The bootloader is on the iPod, but it couldn't be read back to check it. " +
        "RockWheel's files aren't on the iPod yet: run the installer again to finish.")
    if ($on -ne (Get-Sha256 ([IO.File]::ReadAllBytes($file)) 8)) { Die "The bootloader on the iPod isn't the one written." }
}

# a zip into the iPod: each file put in place, replacing the one there
# The archive's files under Root; with Only, just the files it names
function Expand-Into([string]$Zip, [string]$Root, [string[]]$Only = $null) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead($Zip)
    try {
        foreach ($e in $z.Entries) {
            if ($e.FullName -match '(^|[\\/])\.\.([\\/]|$)') { continue }
            if ($null -ne $Only -and $Only -cnotcontains $e.FullName) { continue }
            $target = Get-IPodPath $Root $e.FullName
            if ($e.FullName.EndsWith('/')) {
                New-Item -ItemType Directory -Force -Path $target | Out-Null
                continue
            }
            $dir = Split-Path -Parent $target
            if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
            [IO.Compression.ZipFileExtensions]::ExtractToFile($e, $target, $true)
        }
    } finally {
        $z.Dispose()
    }
}

# What a stop says the run changed: on a classic in Apple's disk mode,
# Put-Description writes the iPod's own description before the question and
# the room check that can still stop the run
function Get-Unchanged([string]$Nothing) {
    if ($script:DescriptionPut) {
        return "Only the iPod's own description (iPod_Control\Device\SysInfoExtended) was written; nothing else was changed."
    }
    return $Nothing
}

# Stops before the archive's files go on if they don't fit: cut
# short, a copy leaves the new firmware with some of the old one's fonts and
# languages. What the archive replaces on the iPod gives its room back, so an
# update needs far less than a first install; a plain Rockbox folder that is
# moved aside gives none. 40 MB are kept spare for the file system's clusters.
function Test-Room([string]$Zip, [string]$Root, [bool]$Moving) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $need = [long]0
    $z = [IO.Compression.ZipFile]::OpenRead($Zip)
    try {
        foreach ($e in $z.Entries) {
            if ($e.FullName.EndsWith('/')) { continue }
            $need += $e.Length
            $target = Get-IPodPath $Root $e.FullName
            if (-not $Moving -and (Test-Path -LiteralPath $target -PathType Leaf)) { $need -= (Get-Item -LiteralPath $target -Force).Length }
        }
    } finally {
        $z.Dispose()
    }
    $need += 40MB
    $free = (New-Object IO.DriveInfo ([IO.Path]::GetPathRoot($Root))).AvailableFreeSpace
    if ($free -lt $need) {
        $more = [long][Math]::Ceiling(($need - $free) / 1MB)
        Die "The iPod needs $more MB more free space for this update. Free some up (remove a few albums in iTunes) and run the installer again. $(Get-Unchanged 'Nothing has been changed on the iPod.')"
    }
}

# RockWheel on the iPod, by what its firmware leaves in .rockbox: 'info' when
# rockbox-info.txt says "Distribution: RockWheel", as every build of the
# firmware's since 3.0 writes it (its tools/mkinfo.pl); 'marker' for the file
# every release before 3.0 has, and 3.0's zips keep (tools/buildzip.pl);
# 'state' for neither but RockWheel's own files, which plain Rockbox never
# writes: its health log, written at every USB connection since 1.4.0
# (apps/health_log.c), or the ids of the songs of the last sync, written by
# every sync's import since 1.3.0 (apps/itunesdb.h). '' for another firmware's
# .rockbox, or none. The app and install.sh have the same rule
# (RockWheel-Installer's core/src/state.rs, rockwheel_sign()): the first
# Distribution line with a value counts, as the app reads it.
function Get-RockWheelSign([string]$Root) {
    $info = Get-IPodPath $Root '.rockbox/rockbox-info.txt'
    if (Test-Path -LiteralPath $info -PathType Leaf) {
        $text = ''
        try {
            $s = [IO.File]::OpenRead($info)
            try {
                $buf = New-Object byte[] 65536
                $n = 0
                while ($n -lt $buf.Length) {
                    $got = $s.Read($buf, $n, $buf.Length - $n)
                    if ($got -le 0) { break }
                    $n += $got
                }
                $text = [Text.Encoding]::UTF8.GetString($buf, 0, $n)
            } finally {
                $s.Dispose()
            }
        } catch {
            $text = ''    # unread, it says nothing: the other signs, or the question
        }
        foreach ($line in ($text -split "`r?`n")) {
            $i = $line.IndexOf(':')
            if ($i -lt 0 -or $line.Substring(0, $i).Trim() -cne 'Distribution') { continue }
            $value = $line.Substring($i + 1).Trim()
            if ($value -eq '') { continue }
            if ($value -ceq $Distribution) { return 'info' }
            break
        }
    }
    if (Test-Path -LiteralPath (Get-IPodPath $Root $Marker) -PathType Leaf) { return 'marker' }
    foreach ($f in $RockWheelState) {
        if (Test-Path -LiteralPath (Get-IPodPath $Root $f) -PathType Leaf) { return 'state' }
    }
    return ''
}

# Another firmware's .rockbox is renamed, so that its settings and database
# don't meet RockWheel's, never on a guess: only once the person says yes.
# $script:Aside is $true then, and $script:Old the name it gets; in a dry run,
# $true once it says it would ask. A RockWheel known only by its own files is
# updated in place, and the run says so. No answer, as from a PowerShell that
# can't ask, is no.
function Confirm-Aside([string]$Root) {
    if (-not (Test-Path -LiteralPath (Join-Path $Root '.rockbox') -PathType Container)) { return }
    $sign = Get-RockWheelSign $Root
    if ($sign -eq 'info' -or $sign -eq 'marker') { return }
    if ($sign -eq 'state') {
        Say ''
        Say "    RockWheel's own files are in .rockbox, but not the file that marks it as"
        Say "    RockWheel's: it is updated in place."
        return
    }
    if ($DryRun) {
        Say "    Would ask whether to rename the .rockbox folder, which isn't RockWheel's, to"
        Say '    .rockbox-old-<date>.'
        $script:Aside = $true
        return
    }
    $script:Old = '.rockbox-old-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
    Say ''
    Say "The .rockbox folder on this iPod isn't RockWheel's. It will be renamed"
    Say "$($script:Old) and stay on the iPod, and its settings and database"
    Say "won't carry over to RockWheel."
    $r = $null
    try { $r = Read-Host 'Rename it and install RockWheel? [y/N]' } catch { $r = $null }
    if ($null -eq $r) {
        if ($script:DescriptionPut) {
            Die "Renaming the .rockbox folder needs a yes, and no answer came. $(Get-Unchanged '') Run the installer in a PowerShell window to answer."
        }
        Die 'Nothing was changed: renaming the .rockbox folder needs a yes, and no answer came. Run the installer in a PowerShell window to answer.'
    }
    if ($r.Trim() -notmatch '^(y|yes)$') { Die "Stopped. $(Get-Unchanged 'Nothing was changed.')" }
    $script:Aside = $true
}

# Before the bootloader goes on and before an old folder is moved aside, so
# that a refusal leaves the iPod as it was, but for a classic's description
# (Get-Unchanged); the question about another firmware's .rockbox too
# (Confirm-Aside), which a dry run says it would ask
function Confirm-Room([string]$Root) {
    Confirm-Aside $Root
    if ($DryRun) { return }
    Test-Room (Join-Path $script:Files $script:Model.Firmware) $Root $script:Aside
}

function Copy-Firmware([string]$Root) {
    Step 'Copying the firmware'
    if (Would "copy the files of $($script:Model.Firmware) to the iPod") { return }
    # Plain Rockbox's settings and database don't carry over: its folder goes
    # aside, as the person agreed (Confirm-Aside)
    $rockbox = Join-Path $Root '.rockbox'
    if ($script:Aside -and (Test-Path -LiteralPath $rockbox)) {
        try { Rename-Item -LiteralPath $rockbox -NewName $script:Old } catch { Die "Couldn't move the old .rockbox folder aside." }
        Say "    Your previous Rockbox folder is now $($script:Old) on the iPod."
    }
    try { Expand-Into (Join-Path $script:Files $script:Model.Firmware) $Root } catch { Die 'Copying failed. Is the iPod full?' }
}

# Rockbox's games for Extras > Games, in an archive of their own: asked about
# while they aren't on the iPod, then kept up to date with the firmware. The
# choice is kept on the iPod, so that an update keeps it: an empty
# .rockbox/no-extra-games for none of them, and .rockbox/extra-games with the
# chosen games' names, one a line, while some of them but not all are chosen.
# Neither file with the games there is all of them.

# An archive's files, without its folders
function Get-ZipFiles([string]$Zip) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead($Zip)
    try {
        return @($z.Entries | Where-Object { -not $_.FullName.EndsWith('/') } | ForEach-Object { $_.FullName })
    } finally {
        $z.Dispose()
    }
}

# -GameList's names as one list: "sudoku,2048" comes as one string through
# -File, as two from a script block
function Get-GameList {
    return @($GameList | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim().ToLowerInvariant() } |
        Where-Object { $_ } | Select-Object -Unique)
}

# The release's games, by their plugins right in the games' folder, in the
# archive's order
function Get-ReleaseGames([string[]]$Files) {
    $out = New-Object System.Collections.Generic.List[string]
    foreach ($f in $Files) {
        if ($f -cmatch '^\.rockbox/rocks/games/([a-z0-9_-]{1,64})\.rock$' -and -not $out.Contains($Matches[1])) { $out.Add($Matches[1]) }
    }
    return $out.ToArray()
}

# A file right in the games' folder: its name there. Nothing for any other
# path, nor for . or .. or a name with a backslash.
function Get-GamesLeaf([string]$Path) {
    if ($Path -cmatch '^\.rockbox/rocks/games/([^/\\]+)$' -and $Matches[1] -cne '.' -and $Matches[1] -cne '..') { return $Matches[1] }
    return ''
}

# The game a file right in the games' folder goes with, of Games, by
# buildzip.pl's rule as the app has it: the name up to the first dot is the
# game's, or starts with the game's and "_" (sokoban.levels goes with
# Sokoban); the longest name wins. Nothing for a file of no game's.
function Get-GameOf([string]$Leaf, [string[]]$Games) {
    $stem = $Leaf.Split('.')[0]
    $best = ''
    foreach ($g in $Games) {
        $his = $stem -ceq $g -or $stem.StartsWith($g + '_', [StringComparison]::Ordinal)
        if ($his -and $g.Length -gt $best.Length) { $best = $g }
    }
    return $best
}

# The games a .rockbox/extra-games names, in any case (a file made by hand):
# lines with # and anything that isn't a plugin's name skipped, each name
# once. A leading byte order mark, which Notepad and TextEdit may write, is
# no part of the first name.
function Read-Chosen([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return @() }
    $fs = [IO.File]::OpenRead($Path)
    try {
        $buf = New-Object byte[] ([Math]::Min($fs.Length, 65536))
        $n = $fs.Read($buf, 0, $buf.Length)
    } finally {
        $fs.Dispose()
    }
    $text = [Text.Encoding]::UTF8.GetString($buf, 0, $n)
    if ($text.StartsWith([string][char]0xFEFF, [StringComparison]::Ordinal)) { $text = $text.Substring(1) }
    $out = New-Object System.Collections.Generic.List[string]
    foreach ($line in ($text -split "`r?`n")) {
        $l = $line.Trim().ToLowerInvariant()
        if ($l -cmatch '^[a-z0-9_-]{1,64}$' -and -not $out.Contains($l) -and $out.Count -lt 256) { $out.Add($l) }
    }
    return $out.ToArray()
}

# -GameList: each name one of the release's games, before anything changes
function Test-GameList {
    if ($GameList.Count -eq 0) { return }
    if ($Games -or $NoGames) { Die 'Choose one of -Games, -GameList and -NoGames.' }
    $names = @(Get-GameList)
    $form = "-GameList takes the games' names with commas between them, as in -GameList sudoku,2048"
    if ($names.Count -eq 0) { Die $form }
    foreach ($n in $names) { if ($n -cnotmatch '^[a-z0-9_-]{1,64}$') { Die $form } }
    $zip = Join-Path $script:Files $script:Model.Games
    if (-not (Test-Path -LiteralPath $zip)) { return }    # none with this release: Copy-Games says so
    $release = @(Get-ReleaseGames @(Get-ZipFiles $zip))
    foreach ($n in $names) {
        if ($release -cnotcontains $n) { Die "This release has no game called $n. Its games are $((@($release | Sort-Object)) -join ', ')." }
    }
}

# Takes off the iPod the files of the games in Of that aren't in Keep: the
# ones the games' archive (List, its files) has for them and the former
# games' table lists, right in the games' folder, never one the firmware's
# archive has; with none kept, also the archive's files there of no game's.
# High scores and saves are in no archive, so they stay.
function Remove-Games([string]$Root, [string[]]$Of, [string[]]$Keep, [string[]]$List) {
    $fw = @(Get-ZipFiles (Join-Path $script:Files $script:Model.Firmware))
    $former = @($FormerGames.GetEnumerator() | ForEach-Object { foreach ($f in $_.Value) { "$GamesDir/$f" } })
    foreach ($f in @(@($List) + $former)) {
        $leaf = Get-GamesLeaf $f
        if (-not $leaf) { continue }
        $g = Get-GameOf $leaf $Of
        if ($g) {
            if ($Keep -ccontains $g) { continue }
        } elseif ($Keep.Count -gt 0) {
            continue
        }
        if ($fw -ccontains $f) { continue }
        Remove-Item -LiteralPath (Get-IPodPath $Root $f) -Force -ErrorAction SilentlyContinue
    }
}

function Copy-Games([string]$Root) {
    $zip = Join-Path $script:Files $script:Model.Games
    if (-not (Test-Path -LiteralPath $zip)) {    # a release or -From folder without them
        if ($Games -or $NoGames -or $GameList.Count -gt 0) { Say ''; Say '    There are no games with this release, so they were left as they are.' }
        return
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        $files = @($z.Entries | Where-Object { -not $_.FullName.EndsWith('/') } | ForEach-Object { $_.FullName })
        $size = ($z.Entries | Measure-Object -Property Length -Sum).Sum
    } finally {
        $z.Dispose()
    }
    $release = @(Get-ReleaseGames $files)
    $former = @($FormerGames.Keys)
    $count = $release.Count
    $mb = '{0:0.0}' -f ($size / 1MB)
    $declined = Get-IPodPath $Root '.rockbox/no-extra-games'
    $chosen = Get-IPodPath $Root '.rockbox/extra-games'
    $have = $false
    foreach ($g in @($release + $former)) {
        if (Test-Path -LiteralPath (Get-IPodPath $Root "$GamesDir/$g.rock") -PathType Leaf) { $have = $true }
    }
    $kept = @(Read-Chosen $chosen)
    # a choice that names none of the games known (a typo) is no choice
    if (@($kept | Where-Object { @($release + $former) -ccontains $_ }).Count -eq 0) { $kept = @() }

    if ($NoGames) {
        $wanted = @()
    } elseif ($Games) {
        $wanted = $release
    } elseif ($GameList.Count -gt 0) {
        $list = @(Get-GameList)
        $wanted = @($release | Where-Object { $list -ccontains $_ })
    } elseif ($kept.Count -gt 0 -and ($have -or -not (Test-Path -LiteralPath $declined))) {
        # the games chosen before; no-extra-games is the newer word while
        # none of them is there
        $wanted = @($release | Where-Object { $kept -ccontains $_ })
        if ($wanted.Count -gt 0) {
            Say ''
            Say "    The games you chose are kept: $($wanted -join ', '). To change them, run the"
            Say '    installer again with -GameList or -Games, as Script options in docs/advanced.md shows.'
        }
    } elseif ($have) {
        $wanted = $release
    } else {
        Say ''
        if (Test-Path -LiteralPath $declined) {
            Say '    The extra games are left out, as you chose before. To add them, run the'
            Say '    installer again with -Games, as Script options in docs/advanced.md shows.'
            return
        }
        if ($DryRun) {
            Say "    Would ask whether to add $count games from Rockbox to Extras > Games."
            return
        }
        $r = Read-Host "Add $count games from Rockbox to Extras > Games? About $mb MB. [y/N]"
        if ($r -notmatch '^(y|yes)$') {
            New-Item -ItemType File -Force -Path $declined | Out-Null
            Say '    Not added, and not asked again. To add them later, run the installer'
            Say '    again with -Games, as Script options in docs/advanced.md shows.'
            return
        }
        $wanted = $release
    }

    if ($wanted.Count -eq 0) {
        Step 'Taking the extra games off the iPod'
        if (Would "remove the $count games of Extras > Games that came with $($script:Model.Games)") { return }
        Remove-Games $Root @($release + $former) @() $files
        New-Item -ItemType File -Force -Path $declined | Out-Null
        Remove-Item -LiteralPath $chosen -ErrorAction SilentlyContinue
        return
    }
    $all = $wanted.Count -eq $count
    Step 'Copying the games'
    if ($all) {
        if (Would "copy the files of $($script:Model.Games) to the iPod") { return }
        Remove-Item -LiteralPath $chosen -ErrorAction SilentlyContinue
        Remove-Games $Root $former @() @()
        try { Expand-Into $zip $Root } catch { Die 'Copying the games failed. Is the iPod full?' }
    } else {
        if (Would "copy $($wanted -join ', ') from $($script:Model.Games) to the iPod, and take the other games off") { return }
        # the choice first: a run cut short keeps it, and the next one completes it
        $text = "# The extra games to keep on this iPod, chosen in the RockWheel app or a script.`n" +
            "# The others are taken off at each install or update.`n" + (($wanted | ForEach-Object { "$_`n" }) -join '')
        try { [IO.File]::WriteAllText($chosen, $text) } catch { Die "Couldn't write the choice of games on the iPod." }
        Remove-Item -LiteralPath $declined -ErrorAction SilentlyContinue
        Remove-Games $Root @($release + $former) $wanted $files
        # the chosen games' files, and the archive's of no game's
        $only = @($files | Where-Object {
            $leaf = Get-GamesLeaf $_
            if (-not $leaf) { return $true }
            $g = Get-GameOf $leaf $release
            return (-not $g) -or ($wanted -ccontains $g)
        })
        try { Expand-Into $zip $Root $only } catch { Die 'Copying the games failed. Is the iPod full?' }
    }
    Remove-Item -LiteralPath $declined -ErrorAction SilentlyContinue
}

# --- playlist folders ----------------------------------------------------------

# iTunes leaves playlist folders out of what it syncs to these iPods. It
# knows them, by the same persistent IDs the iPod's database has for the
# playlists: a line for each folder and for each playlist in one, which
# RockWheel reads at the import after a sync.
function Get-Id($ITunes, $Object) {
    try {
        return '{0:X8}{1:X8}' -f $ITunes.ITObjectPersistentIDHigh($Object), $ITunes.ITObjectPersistentIDLow($Object)
    } catch {
        $high = 0
        $low = 0
        $ITunes.GetITObjectPersistentIDs($Object, [ref]$high, [ref]$low)
        return '{0:X8}{1:X8}' -f $high, $low
    }
}

function Read-Folders {
    try {
        $it = New-Object -ComObject iTunes.Application
    } catch {
        Die "Couldn't reach iTunes. Install iTunes from Apple's website (the one from the Microsoft Store can't be reached by scripts), open it once, and run this again."
    }
    $lines = New-Object System.Collections.Generic.List[string]
    $folders = 0
    try {
        foreach ($p in $it.LibrarySource.Playlists) {
            if ($p.Kind -ne 2) { continue }            # a user playlist
            $parent = $null
            try { $parent = $p.Parent } catch { $parent = $null }
            $parentId = '-'
            if ($parent) { $parentId = Get-Id $it $parent }
            if ($p.SpecialKind -eq 4) {                # a folder
                $name = ($p.Name -replace '[\r\n]', ' ')
                $lines.Add("folder $(Get-Id $it $p) $parentId $name")
                $folders++
            } elseif ($parent) {
                $lines.Add("playlist $(Get-Id $it $p) $parentId")
            }
        }
    } finally {
        # let go of iTunes, or it warns at quitting that a script still uses it
        try { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($it) } catch { }
    }
    return [pscustomobject]@{ Lines = $lines; Folders = $folders }
}

function Put-Folders([string]$Root) {
    Step 'Reading your playlist folders from iTunes'
    $r = Read-Folders
    Say "    $($r.Folders) folders."
    if (-not (Test-Path -LiteralPath (Join-Path $Root '.rockbox'))) { Die "RockWheel isn't on this iPod." }
    if (Would 'write them to .rockbox\playlist_folders.txt on the iPod') { return }
    # whole or not at all: written beside it, then put in its place, in UTF-8
    # without a byte order mark and with LF, as the firmware reads it
    $text = "# Playlist folders from iTunes, written by install.ps1 -Folders`n" + (($r.Lines -join "`n") + "`n")
    $tmp = Get-IPodPath $Root '.rockbox/playlist_folders.tmp'
    $dest = Get-IPodPath $Root '.rockbox/playlist_folders.txt'
    try {
        [IO.File]::WriteAllText($tmp, $text, (New-Object System.Text.UTF8Encoding $false))
        Move-Item -LiteralPath $tmp -Destination $dest -Force
    } catch {
        Remove-Item -LiteralPath $tmp -ErrorAction SilentlyContinue
        Die "Couldn't write to the iPod."
    }
    Say '    They show on the iPod after your next sync.'
}

function Eject-IPod([string]$Letter) {
    Step 'Ejecting'
    if (Would 'eject the iPod') { return }
    try {
        (New-Object -ComObject Shell.Application).Namespace(17).ParseName($Letter).InvokeVerb('Eject')
    } catch {
        Say '    Eject it from File Explorer before you unplug it.'
    }
}

# --- the iPod classic -------------------------------------------------------------

# rwclassic.exe is the app's own code for the classic, as a program
# (RockWheel-Installer's core/src/bin/rwclassic.rs): it tells which of its two
# views of its disk the iPod shows and how the disk is laid out, reads Apple's
# description of the iPod, converts it to FAT32 in Apple's place and sends a
# bootloader through the iPod's update mode (DFU). Apple's disk mode shows only
# the part of the disk Apple's software uses; RockWheel, Rockbox and the
# bootloaders show the whole disk, where Apple's firmware area comes first.
# Nothing here writes to the disk itself while the iPod shows its whole disk,
# and the volume is the one rwclassic found, never one by its number.

# USB devices as vid:pid, from Plug and Play's IDs (USB\VID_05AC&PID_1261\<serial>);
# a composite device's interfaces (&MI_00) are left out
function Get-UsbIds {
    foreach ($d in @(Get-CimInstance Win32_PnPEntity | Where-Object { $_.DeviceID -like 'USB\VID_*' })) {
        if ($d.DeviceID -match '^USB\\VID_([0-9A-Fa-f]{4})&PID_([0-9A-Fa-f]{4})(\\|$)') {
            '{0}:{1}' -f $Matches[1].ToLowerInvariant(), $Matches[2].ToLowerInvariant()
        }
    }
}

# The volume's firmware, RockWheel's or Rockbox's, is the classic's
function Test-SaysClassic([string]$Root) {
    $info = Get-IPodPath $Root '.rockbox/rockbox-info.txt'
    if (-not (Test-Path -LiteralPath $info -PathType Leaf)) { return $false }
    try { $text = Get-Content -LiteralPath $info -Raw -ErrorAction Stop } catch { return $false }
    return ($text -cmatch '(?m)^Target: ipod6g\r?$')
}

# RockWheel's plain drive (0781:5567, "RockWheel Drive"), which any RockWheel
# iPod without its GUID shows, with a volume whose firmware is the classic's
function Test-PlainClassic {
    foreach ($disk in @(Get-CimInstance Win32_DiskDrive | Where-Object { $_.Model -match 'RockWheel Drive' })) {
        $letter = Get-IPodVolume $disk
        if ($letter -and (Test-SaysClassic "$letter\")) { return $true }
    }
    return $false
}

# An iPod classic is connected, before ipodpatcher looks at anything: Apple's
# USB ID for the classic (05ac:1261), or the plain drive. Another iPod beside it
# (Apple's iPod IDs, 05ac:1200 to 126f) needs -Drive, as Find-IPod does.
function Test-ClassicConnected {
    $ids = @(Get-UsbIds)
    $apple = @($ids | Where-Object { $_ -match '^05ac:12[0-6][0-9a-f]$' }).Count
    $plain = 0
    if ($ids -notcontains '05ac:1261') {
        if (-not ($ids -contains '0781:5567' -and (Test-PlainClassic))) { return $false }
        $plain = 1
    }
    if (($apple + $plain) -gt 1 -and -not $Drive) {
        Die 'More than one iPod is connected. Leave only the one to install on, or give it with -Drive E:.'
    }
    return $true
}

# rwclassic.exe, checked by the checksum file ipodpatcher.exe is in; SHA256SUMS
# too, for the classic's files
function Get-RwClassic {
    Step 'Getting the files'
    if ($From) {
        $script:Files = (Resolve-Path -LiteralPath $From).Path
    } else {
        $script:Files = $script:Work
        foreach ($f in @('rwclassic.exe', 'SHA256SUMS-windows', 'SHA256SUMS')) {
            Say "    $f"
            Get-Release $f -Missing ': this release has no RockWheel for the iPod classic yet.' | Out-Null
        }
        Test-Sums 'SHA256SUMS-windows' @('rwclassic.exe')
    }
    $script:RwClassic = Join-Path $script:Files 'rwclassic.exe'
    if (-not (Test-Path -LiteralPath $script:RwClassic)) { Die "rwclassic.exe is missing from $($script:Files)" }
    Test-FromSum 'SHA256SUMS-windows' 'rwclassic.exe'
}

# rwclassic's key=value lines (C7), a line each, the value to its end
function Read-RwClassicLines([string]$Path) {
    $said = @{}
    if (Test-Path -LiteralPath $Path) {
        foreach ($l in @(Get-Content -LiteralPath $Path -Encoding UTF8)) {
            $i = $l.IndexOf('=')
            if ($i -gt 0) { $said[$l.Substring(0, $i)] = $l.Substring($i + 1) }
        }
    }
    return $said
}

# rwclassic.exe's runs: what each said, and its status. -Elevate runs them in one
# command line Windows asks permission for once, one after the other, through
# cmd.exe as Invoke-Patcher does: then only the last one's status is known.
# With -Optional, a refused permission gives $null rather than a stop.
function Invoke-RwClassic([string[][]]$Runs, [switch]$Elevate, [switch]$Optional, [string]$Why = "Windows didn't give permission to reach the iPod's disk. Nothing was changed.") {
    $results = New-Object System.Collections.Generic.List[object]
    $outs = New-Object System.Collections.Generic.List[string]
    $errs = New-Object System.Collections.Generic.List[string]
    $quoted = New-Object System.Collections.Generic.List[string]
    for ($i = 0; $i -lt $Runs.Count; $i++) {
        $outs.Add((Join-Path $script:Scratch "rwclassic-$i.out"))
        $errs.Add((Join-Path $script:Scratch "rwclassic-$i.err"))
        Remove-Item -LiteralPath $outs[$i], $errs[$i] -ErrorAction SilentlyContinue
        $quoted.Add((@($Runs[$i]) | ForEach-Object { '"' + $_ + '"' }) -join ' ')
    }
    $codes = @()
    if ($Elevate) {
        $cmds = for ($i = 0; $i -lt $Runs.Count; $i++) {
            '"' + $script:RwClassic + '" ' + $quoted[$i] + ' > "' + $outs[$i] + '" 2> "' + $errs[$i] + '"'
        }
        # cmd /c takes away the first and the last quote of what follows it
        $line = '/d /c "' + ($cmds -join ' & ') + '"'
        try {
            $p = Start-Process -FilePath 'cmd.exe' -ArgumentList $line -Verb RunAs -Wait -PassThru -WindowStyle Hidden
        } catch {
            if ($Optional) { return $null }
            Die $Why
        }
        $codes = @($null) * ($Runs.Count - 1) + @($p.ExitCode)
    } else {
        $codes = @(for ($i = 0; $i -lt $Runs.Count; $i++) {
            $p = Start-Process -FilePath $script:RwClassic -ArgumentList $quoted[$i] -NoNewWindow -Wait -PassThru `
                -RedirectStandardOutput $outs[$i] -RedirectStandardError $errs[$i]
            $p.ExitCode
        })
    }
    for ($i = 0; $i -lt $Runs.Count; $i++) {
        $err = ''
        if (Test-Path -LiteralPath $errs[$i]) { $err = [string](Get-Content -LiteralPath $errs[$i] -Raw) }
        $results.Add([pscustomobject]@{ Code = $codes[$i]; Said = (Read-RwClassicLines $outs[$i]); Error = $err })
    }
    return , $results.ToArray()
}

# What rwclassic said on a failure: its error= line, then the last lines it
# wrote to stderr
function Show-RwClassicError($Result) {
    $lines = @()
    if ($Result.Said -and $Result.Said['error']) { $lines += [string]$Result.Said['error'] }
    $lines += @($Result.Error -split '\r?\n' | Where-Object { $_.Trim() } | Select-Object -Last 5)
    if ($lines.Count -eq 0) { return }
    Say ''
    foreach ($l in $lines) { Say "    $l" }
}

# The bootloader the classic reported (C4) is one RockWheel writes or keeps,
# not one it replaces (C7's bootloader_role)
function Test-ClassicOurs($Said) {
    return ([string]$Said['bootloader']).StartsWith('known:') -and $Said['bootloader_role'] -in @('writes', 'kept')
}

# The classic and its state (C1): what rwclassic find said, and its volume as
# a drive letter ('' for none)
function Find-Classic {
    while ($true) {
        $r = (Invoke-RwClassic @(, @('find')))[0]
        if ($r.Code -eq 0) { break }
        if ($r.Code -eq 4) {
            Say 'No iPod classic found to install on, or more than one. Leave only the one'
            Say 'connected, and wait until it shows up in File Explorer.'
            if ((Read-Host 'Press Enter to look again, or type q to stop') -eq 'q') { Die 'Stopped. Nothing was changed.' }
        } elseif ($r.Code -eq 5) {
            Die "No permission to look at the iPod's disk. Nothing was changed."
        } elseif ($r.Code -eq 6) {
            Die "Couldn't read the iPod's disk. Unplug it, connect it again and run this again. Nothing was changed."
        } else {
            Show-RwClassicError $r
            Die "Couldn't look at the iPod. Nothing was changed."
        }
    }
    $s = $r.Said
    # a whole disk, as rwclassic names it on Windows: PhysicalDriveN or N
    if ([string]$s['disk'] -notmatch '^(\\\\\.\\)?(PhysicalDrive)?\d+$') { Die "Couldn't look at the iPod. Nothing was changed." }
    $letter = ''
    if ($s['mount'] -match '^([A-Za-z]:)\\?$') { $letter = $Matches[1].ToUpperInvariant() }
    $script:ClassicSeen = $true
    return [pscustomobject]@{ Said = $s; Disk = [string]$s['disk']; Letter = $letter }
}

# Apple's description of the iPod is whole: at most 15,376 bytes, ending in
# </plist> with white space left out, an iPod classic's (FamilyID 11). The
# firmware gives iTunes the file only when it ends so and is this iPod's, and
# its own description otherwise (firmware/usbstack/usb_storage.c)
function Test-DescriptionWhole([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -eq 0 -or $bytes.Length -gt 15376) { return $false }
    $flat = [Text.Encoding]::ASCII.GetString($bytes) -replace '[ \t\r\n]', ''
    # ordinal: a culture-aware EndsWith skips NULs, which a cut file padded with them ends in
    return ($flat.EndsWith('</plist>', [StringComparison]::Ordinal) -and $flat.Contains('<key>FamilyID</key><integer>11</integer>'))
}

function Get-DescriptionGuid([string]$Path) {
    $flat = [IO.File]::ReadAllText($Path) -replace '[ \t\r\n]', ''
    if ($flat -match '<key>FireWireGUID</key><string>([0-9A-Fa-f]{16})</string>') { return $Matches[1].ToUpperInvariant() }
    return ''
}

# Apple's version is the latest for the iPod, before a bootloader goes in: an
# Update in iTunes afterwards removes RockWheel's bootloader
function Test-ClassicVersion($Result) {
    $s = $Result.Said
    if ($s['ok'] -eq 'yes') { return }
    if ($s['ok'] -eq 'old') {
        Die "This iPod has Apple's software $($s['version']), and RockWheel needs $($s['latest']). Update it before RockWheel goes on: an Update in iTunes afterwards removes RockWheel's bootloader. Select the iPod in iTunes and click Update on its Summary page, not Restore: Update keeps your music. Then run this again. Nothing was changed."
    }
    Say ''
    Say "RockWheel couldn't read which Apple software this iPod has. On the iPod, open"
    if ($s['latest']) {
        Say "Settings > About. The Version line must say $($s['latest'])."
        $q = "Type yes if it says $($s['latest']), anything else to stop"
    } else {
        Say 'Settings > About. The Version line must be the latest Apple has for it, as an'
        Say 'Update in Finder or iTunes makes it.'
        $q = 'Type yes if it is, anything else to stop'
    }
    if ($DryRun) { Say "    Would ask: $q"; return }
    if ((Read-Host $q) -ne 'yes') { Die 'Stopped. Nothing was changed.' }
}

# An update that read no description goes on: what iTunes is given until one
# is read, the firmware's 6.5G template where the file isn't whole
function Show-NoDescription([string]$Root) {
    Say ''
    if ($Root -and (Test-DescriptionWhole (Get-IPodPath $Root 'iPod_Control/Device/SysInfoExtended'))) {
        Say "The iPod's description stays as it is, for iTunes."
    } else {
        Say "Until RockWheel reads this iPod's own description, iTunes shows it as a 120 GB"
        Say 'iPod classic.'
    }
}

# The description where the firmware serves it from (C5): a whole one of this
# iPod's, when the iPod has none, or one that isn't whole or isn't its own
function Put-Description([string]$Root) {
    $new = Join-Path $script:Scratch 'description'
    if (-not (Test-DescriptionWhole $new)) { return }
    $dest = ''
    if ($Root) {
        $dest = Get-IPodPath $Root 'iPod_Control/Device/SysInfoExtended'
        if ((Test-DescriptionWhole $dest) -and (Get-DescriptionGuid $dest) -eq (Get-DescriptionGuid $new)) { return }
    }
    if (Would 'put the iPod''s own description, for iTunes, in iPod_Control\Device\SysInfoExtended') { return }
    if (-not $Root) { Die "The iPod's music partition isn't in File Explorer." }
    $tmp = "$dest.tmp"
    try {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
        Copy-Item -LiteralPath $new -Destination $tmp -Force
        Move-Item -LiteralPath $tmp -Destination $dest -Force
    } catch {
        Remove-Item -LiteralPath $tmp -ErrorAction SilentlyContinue
        Die "Couldn't write to the iPod."
    }
    $script:DescriptionPut = $true
}

# Apple's layout, with an empty FAT32 where Apple's software and RockWheel's
# bootloader both find it (C2); only in Apple's disk mode, after ERASE. The
# plan, taken before the question, is read with the description in one
# permission; the conversion refuses a disk that has changed since.
function Convert-Classic($Found, $Plan) {
    $s = $Found.Said
    Say ''
    switch ($s['layout']) {
        'mac' { Say 'This iPod is Mac-formatted, and RockWheel needs FAT32.' }
        'misplaced_fat' {
            Say "This iPod's music volume isn't where the iPod classic needs it: RockWheel starts"
            Say 'only from the place Apple puts it, and formatting it there again erases it.'
        }
        'unfinished' {
            Say "The iPod's change to FAT32 didn't finish. RockWheel can do it again. Don't"
            Say 'format it in Windows, which may offer to.'
        }
    }
    Say 'CONVERTING ERASES EVERYTHING ON THE IPOD: music, photos and anything else you'
    Say "keep on it. When RockWheel is installed, a sync from iTunes brings back what's"
    Say 'in your library; plays and ratings not yet synced to iTunes are lost, so sync'
    Say "once first. Apple's software stays on the iPod classic, beside RockWheel."
    if ($Plan.Code -ne 0 -or -not $Plan.Said['identity']) {
        Show-RwClassicError $Plan
        Die "RockWheel can't convert this iPod. Nothing was changed."
    }
    if (-not $DryRun) {
        $r = Read-Host 'Type ERASE to erase this iPod, anything else to stop'
        if ($r -cne 'ERASE') { Die 'Stopped. Nothing was changed.' }
    }
    Step 'Converting the iPod to FAT32'
    if (Would "write Apple's layout and an empty FAT32 volume to the iPod's disk") { return $Found }
    Say 'Close any File Explorer window on the iPod: Windows will ask for permission to'
    Say "write the iPod's disk directly."
    $c = (Invoke-RwClassic @(, @('convert', '--disk', $Found.Disk, '--identity', $Plan.Said['identity'], '--confirm', 'ERASE')) -Elevate)[0]
    switch ($c.Code) {
        0 { }
        { $_ -in 1, 2, 4 } { Show-RwClassicError $c; Die "The iPod wasn't converted. Nothing was changed." }
        3 {
            # converted, not seen mounted within rwclassic's wait: found again below
            if ($c.Said['state'] -ne 'converted') { Show-RwClassicError $c }
            switch ($c.Said['state']) {
                'restored' { Die 'Converting failed, and the iPod was put back as it was. Nothing was changed.' }
                'unfinished' { Die "Converting stopped part way: the iPod is erased, but not yet FAT32. Run this again to do it once more; don't format it in Windows." }
                'converted' { }
                default { Die 'Converting failed after it began. Restore the iPod in iTunes: that erases it. Then run this again.' }
            }
        }
        5 { Die "No permission to write the iPod's disk. Nothing was changed." }
        6 { Die "Couldn't read the iPod's disk. Nothing was changed." }
        default { Show-RwClassicError $c; Die 'Converting failed.' }
    }
    $after = Find-Classic
    if ($after.Said['layout'] -ne 'apple_fat' -or -not $after.Letter) {
        Die "The iPod is converted, but its new volume hasn't shown up. Unplug it, connect it again and run this again."
    }
    return $after
}

# Ejected, so that RockWheel or Apple's disk mode lets go of the disk; before
# the update mode it has to be
function Eject-Classic([string]$Letter, [switch]$BeforeDfu) {
    if ($Letter) {
        Eject-IPod $Letter
        if (-not $BeforeDfu -or $DryRun) { return }
        for ($i = 0; $i -lt 20 -and (Test-Path -LiteralPath "$Letter\"); $i++) { Start-Sleep -Milliseconds 250 }
        if (Test-Path -LiteralPath "$Letter\") {
            $why = $script:Resume
            if (-not $why) { $why = 'Nothing was changed.' }
            Die "Couldn't eject the iPod. Close any File Explorer window on the iPod. $why"
        }
    }
    # with no letter there is no volume to let go of
    if ($BeforeDfu) { $script:ClassicLeft = $true }
}

function Show-DfuSteps {
    Say ''
    Say 'Put the iPod into its update mode:'
    Say '  1. Keep the iPod connected.'
    Say '  2. Slide the Hold switch on, then off.'
    Say '  3. Press and hold Menu and the centre button. After about 6 seconds the iPod'
    Say '     restarts.'
    Say '  4. Keep holding for about 8 seconds more, until the screen stays black. Then'
    Say '     let go.'
    Say ''
    Say 'Waiting up to 3 minutes for the iPod in update mode. Follow the steps now.'
}

# A try that didn't succeed, in the app's words for it (C8); $true when the
# person can try again
function Show-DfuFailure([string]$Outcome, [string]$Mode) {
    Say ''
    switch ($Outcome) {
        'taken_over' {
            Say 'The iPod left its update mode before RockWheel could send to it: another program'
            Say 'may have taken it. Nothing was changed. If iTunes is open, quit it. Then hold'
            Say 'Menu and the centre button until the iPod restarts, and try again.'
            return $true
        }
        { $_ -in 'send_failed', 'not_run' } {
            Say "The bootloader didn't reach the iPod. Nothing was changed. Hold Menu and the"
            Say 'centre button until the iPod restarts, then try again.'
            return $true
        }
        'no_device' {
            Say "The iPod didn't appear in update mode. Nothing was changed. Try the steps again."
            return $true
        }
        'several_devices' {
            Say 'More than one iPod is in update mode. Nothing was changed. Leave only the one to'
            Say 'install on connected, then try again.'
            return $true
        }
        'refused' {
            if ($Mode -eq 'uninstall') {
                Say "The iPod didn't take the change, and it starts as before: Apple's software isn't"
                Say "behind RockWheel's bootloader in its memory. Nothing was changed."
                return $false
            }
            Say "The iPod didn't take the bootloader, and it starts as before. Did you hear one"
            Say 'low tone, or two?'
            if ($DryRun) { return $false }
            if ((Read-Host "Type 1 or 2, or press Enter if you aren't sure") -eq '2') {
                $script:NoResume = $true
                Say "There's no room for it in the iPod's memory. Nothing was changed. Please report"
                Say "this at https://github.com/$Repo/issues, with what this window says."
            } else {
                Say 'Nothing was changed.'
            }
            return $false
        }
        'damaged' {
            $script:NoResume = $true
            Say "The iPod's start-up memory may be damaged. Restore it in iTunes: that erases it."
            Say 'Your music comes back with a sync.'
            return $false
        }
        'no_return' {
            if ($Mode -eq 'uninstall') {
                Say "The iPod hasn't come back. If it starts Apple's software, RockWheel's"
                Say 'bootloader is removed. If the screen is black, hold Menu and the centre button'
                Say 'until the iPod restarts.'
                return $false
            }
            Say "The iPod hasn't come back. If its screen shows RockWheel, the bootloader is"
            Say 'installed: choose Sync on it, or set Settings > Connections > USB to Sync. If'
            Say 'the screen is black, hold Menu and the centre button until the iPod restarts.'
            return $false
        }
        'driver_missing' {
            Say "Windows has no driver for the iPod's update mode. Nothing was changed. Install"
            Say "iTunes from Apple's website, then try again."
            return $false
        }
        'permission' {
            Say "RockWheel wasn't allowed to use the iPod's update mode. Nothing was changed."
            return $false
        }
        'wrong_image' {
            Say "The file to send isn't the one this installer expects. Nothing was changed."
            return $false
        }
    }
    Say "The iPod's update mode didn't finish."
    return $false
}

# rwclassic watches for the iPod in update mode, sends the image once the iPod
# has been there 1.5 s (an image sent the moment it appears doesn't run) and
# watches it restart (C3); its lines, read as it writes them, say how far it
# is. With an administrator's permission, asked before the steps.
# Up to 3 tries in a run. It takes an iPod in update mode only after the
# classic's disk was seen and left in this run (C7): here, found and then
# ejected, which --seen tells it.
function Invoke-ClassicDfu([string]$Mode) {
    $m = $script:Model
    if ($Mode -eq 'install') {
        $image = Join-Path $script:Files $m.Bootloader
        $sha = $m.BootloaderSha256
        Step 'Installing the bootloader'
        Say "RockWheel's bootloader goes into the iPod's own memory, beside Apple's software."
    } else {
        $image = Join-Path $script:Files $m.Uninstaller
        $sha = $m.UninstallerSha256
        Step "The iPod's update mode"
    }
    if (Would "put the iPod into its update mode and send $(Split-Path -Leaf $image), with the steps for it") { return }
    if (-not ($script:ClassicSeen -and $script:ClassicLeft)) {
        $why = $script:Resume
        if (-not $why) { $why = 'Nothing was changed.' }
        Die "The iPod wasn't found and ejected first. $why"
    }
    $out = Join-Path $script:Scratch 'dfu.out'
    $err = Join-Path $script:Scratch 'dfu.err'
    $script:NoResume = $false
    $outcome = ''
    for ($try = 1; $try -le 3; $try++) {
        Remove-Item -LiteralPath $out, $err -ErrorAction SilentlyContinue
        Say 'Windows will ask for permission to use the iPod''s update mode.'
        $line = '/d /c ""' + $script:RwClassic + '" "dfu" "--' + $Mode + '" "' + $image + '" "--sha256" "' + $sha +
            '" "--timeout" "180" "--seen" > "' + $out + '" 2> "' + $err + '""'
        try {
            $p = Start-Process -FilePath 'cmd.exe' -ArgumentList $line -Verb RunAs -PassThru -WindowStyle Hidden
        } catch {
            Die "Windows didn't give permission to use the iPod's update mode. $($script:Resume)"
        }
        $null = $p.Handle    # its exit code stays readable once it has ended
        $done = 0
        $letGo = $false
        $outcome = ''
        while ($true) {
            $ended = $p.HasExited
            $lines = @()
            if (Test-Path -LiteralPath $out) {
                try {
                    $fs = [IO.File]::Open($out, 'Open', 'Read', 'ReadWrite')
                    try { $text = (New-Object IO.StreamReader($fs)).ReadToEnd() } finally { $fs.Dispose() }
                    $lines = @($text -split '\r?\n')
                    # a line still being written waits for its end
                    if (-not $ended) { $lines = @($lines | Select-Object -First ($lines.Count - 1)) }
                } catch {
                    $lines = @()
                }
            }
            for (; $done -lt $lines.Count; $done++) {
                $l = $lines[$done]
                switch -regex ($l) {
                    '^waiting=1$' { Show-DfuSteps }
                    '^(dfu=seen|release=1)$' {
                        if (-not $letGo) {
                            $letGo = $true
                            if ($Mode -eq 'install') { Say 'Let go of the buttons. Sending the bootloader.' }
                            else { Say 'Let go of the buttons. Sending the uninstaller.' }
                        }
                    }
                    '^sent=1$' { Say "You'll hear a short high beep, then two beeps, low and high, and the iPod restarts." }
                    '^left=1$' { Say 'The iPod is restarting.' }
                    '^outcome=' { $outcome = $l.Substring(8) }
                }
            }
            if ($ended) { break }
            Start-Sleep -Milliseconds 200
        }
        $p.WaitForExit()
        $code = $p.ExitCode
        if ($code -eq 0 -and (($Mode -eq 'install' -and $outcome -eq 'installed') -or ($Mode -eq 'uninstall' -and $outcome -eq 'removed'))) {
            Say ''
            if ($Mode -eq 'install') { Say "RockWheel's bootloader is installed." }
            else { Say "RockWheel's bootloader is removed: the iPod starts Apple's software again." }
            return
        }
        if ($code -eq 5 -and -not $outcome) { $outcome = 'permission' }
        if (-not $outcome) {
            Show-RwClassicError ([pscustomobject]@{ Said = (Read-RwClassicLines $out); Error = [string](Get-Content -LiteralPath $err -Raw -ErrorAction SilentlyContinue) })
        }
        if (-not (Show-DfuFailure $outcome $Mode)) { break }
        if ($try -ge 3) { break }
        if ((Read-Host 'Press Enter to try again, or type q to stop') -eq 'q') { break }
    }
    if ($outcome -eq 'no_return') {
        if ($Mode -eq 'install') { Die "Nothing more to do if the iPod shows RockWheel; otherwise run this again with -Bootloader." }
        Die "Nothing more to do if the iPod starts Apple's software; otherwise run this again with -Uninstall."
    }
    if ($Mode -eq 'install') {
        if ($script:NoResume) { Die "RockWheel's bootloader isn't installed." }
        Die "RockWheel's bootloader isn't installed. $($script:Resume)"
    }
    Die "RockWheel's bootloader wasn't removed."
}

# After the update mode, the iPod back as a disk is let go of too, once Windows
# has it again
function Eject-ClassicAgain {
    if ($DryRun) { return }
    for ($i = 0; $i -lt 10; $i++) {
        $r = (Invoke-RwClassic @(, @('find')))[0]
        if ($r.Code -eq 0) {
            if ($r.Said['mount'] -match '^([A-Za-z]:)\\?$') { Eject-Classic $Matches[1].ToUpperInvariant() }
            return
        }
        Start-Sleep -Seconds 1
    }
}

function Get-Uninstaller {
    $m = $script:Model
    $f = $m.Uninstaller
    if (-not $From) {
        $missing = ': this release may have no RockWheel for the iPod classic.'
        if (-not (Get-Sums 'SHA256SUMS').ContainsKey($f)) { Die "$f isn't in this release's SHA256SUMS$missing" }
        Say "    $f"
        Get-Release $f -Missing $missing | Out-Null
        Test-Sums 'SHA256SUMS' @($f)
    }
    $path = Join-Path $script:Files $f
    if (-not (Test-Path -LiteralPath $path)) { Die "$f is missing from $($script:Files)" }
    Test-FromSum 'SHA256SUMS' $f
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
    if ($hash -ne $m.UninstallerSha256) { Die "$f isn't the file this installer expects." }
}

# The run on an iPod classic, by its view and layout and what its volume has
# (C1): files only for an update; a first install also puts Apple's
# description in place where Apple's disk mode gives it, and the bootloader in
# through the update mode, after the files. $false when -Drive names another
# iPod: the run goes on as for the others.
function Invoke-Classic {
    $script:Model = $Classic
    $script:Scratch = Join-Path $script:Work 'classic'
    New-Item -ItemType Directory -Force -Path $script:Scratch | Out-Null
    Get-RwClassic
    Step 'Looking for the iPod'
    $found = Find-Classic
    if ($Drive) {
        $want = $Drive.TrimEnd('\').ToUpperInvariant()
        if ($want.Length -eq 1) { $want += ':' }
        if ($found.Letter -ne $want) { return $false }
    }
    $s = $found.Said
    if ($found.Letter) { Say "Found $($found.Letter) ($($found.Disk))." } else { Say "Found $($found.Disk)." }
    if ($s['view'] -eq 'window') { Say "Model: iPod classic, in Apple's disk mode." } else { Say 'Model: iPod classic.' }
    $root = ''
    if ($found.Letter) { $root = "$($found.Letter)\" }

    if ($Folders) {
        if (-not $root) { Die "The iPod's music partition isn't in File Explorer, or RockWheel isn't on it." }
        Put-Folders $root
        return $true
    }
    if ($Uninstall) {
        Get-Uninstaller
        Step 'Removing the bootloader'
        if ((Read-Host "The iPod will start Apple's software again. Your music stays. Type yes to go on") -ne 'yes') {
            Die 'Stopped. Nothing was changed.'
        }
        Eject-Classic $found.Letter -BeforeDfu
        Invoke-ClassicDfu 'uninstall'
        Eject-ClassicAgain
        if ($DryRun) { Step 'Dry run finished. Nothing was changed.'; return $true }
        Say 'Done. The .rockbox folder is still on the iPod and can be deleted from File Explorer.'
        return $true
    }

    $layout = "$($s['view'])/$($s['layout'])"
    $erase = $layout -in @('window/mac', 'window/misplaced_fat', 'window/unfinished')
    if (-not $erase -and $layout -notin @('window/apple_fat', 'physical/physical')) {
        Die "This iPod's disk isn't laid out the way Apple or RockWheel lays it out, so RockWheel leaves it alone. Restore it in iTunes: that erases it. Then run this again. Nothing was changed."
    }
    if (-not $erase -and $s['content'] -eq 'no_volume') {
        if ($s['view'] -eq 'physical') {
            Die "This iPod's music volume can't be used, and RockWheel formats it only in Apple's disk mode. Turn the iPod off (hold Play). Turn it on and at once hold Select and Play until the disk mode screen appears. Then connect it and run this again. Nothing was changed."
        }
        Die "The iPod's music volume isn't in File Explorer. Unplug the iPod, connect it again and run this again. Nothing was changed."
    }
    if (-not $erase -and -not $root) {
        Die "The iPod's music volume isn't in File Explorer. Unplug the iPod, connect it again and run this again. Nothing was changed."
    }
    # §1.4's table (C1). A bootloader the report names as ours proves itself
    # only where RockWheel runs (P); in Apple's disk mode the report may be
    # older than an Update in iTunes, so the DFU is still offered there for
    # any other
    $ours = Test-ClassicOurs $s
    $dfu = 'no'
    $has = "$($s['layout'])/$($s['content'])"
    if ($erase -or $has -in @('apple_fat/none', 'physical/rockbox')) {
        $dfu = 'yes'
    } elseif ($has -eq 'apple_fat/rockbox') {
        $dfu = 'ask'
    } elseif ($has -in @('apple_fat/rockwheel', 'physical/rockwheel')) {
        if (-not $ours) { $dfu = 'ask' }
    } elseif ($has -in @('physical/none', 'physical/other_model', 'apple_fat/other_model')) {
        if (-not $ours) { $dfu = 'yes' }
    }
    if ($Bootloader) { $dfu = 'yes' }
    # before the question, so that nobody answers it and is then refused a name
    Get-ModelFiles
    Test-GameList
    if ($dfu -eq 'ask') {
        Say ''
        if ($s['content'] -eq 'rockbox') {
            Say "Rockbox is on this iPod. RockWheel's bootloader can replace Rockbox's: it starts"
            Say "quietly, and Hold starts Apple's software."
            $q = "Replace it, through the iPod's update mode, after the files? [y/N]"
        } elseif ($s['bootloader_role'] -eq 'replaced' -and $s['view'] -eq 'window') {
            Say "When RockWheel last started on this iPod, it found a bootloader that isn't its"
            Say "own. If the iPod still starts with that one, put RockWheel's in its place."
            $q = "Install RockWheel's bootloader in its place, through the iPod's update mode, after the files? [y/N]"
        } elseif ($s['bootloader_role'] -eq 'replaced') {
            Say "This iPod starts with a bootloader that isn't RockWheel's."
            $q = "Install RockWheel's bootloader in its place, through the iPod's update mode, after the files? [y/N]"
        } else {
            Say "RockWheel can't tell which bootloader this iPod starts with."
            $q = "Install RockWheel's bootloader, through the iPod's update mode, after the files? [y/N]"
        }
        if ($DryRun) {
            Say "    Would ask: $q"
            $dfu = 'yes'
        } elseif ((Read-Host $q) -match '^(y|yes)$') {
            $dfu = 'yes'
        } else {
            $dfu = 'no'
        }
    }

    # Apple's description, and its version before a bootloader goes in; an
    # update asks for no permission just for it where it is already whole
    $plan = $null
    if ($s['view'] -eq 'window') {
        $describe = @('describe', '--disk', $found.Disk, '--out', (Join-Path $script:Scratch 'description'))
        Remove-Item -LiteralPath (Join-Path $script:Scratch 'description') -ErrorAction SilentlyContinue
        if ($erase) {
            Say ''
            Say "Windows will ask for permission to read the iPod's description and its disk."
            $r = Invoke-RwClassic @($describe, @('plan', '--disk', $found.Disk)) -Elevate
            Test-ClassicVersion $r[0]
            $plan = $r[1]
        } elseif ($dfu -eq 'yes') {
            Say ''
            Say "Windows will ask for permission to read the iPod's description from its disk."
            $r = Invoke-RwClassic @(, $describe) -Elevate
            Test-ClassicVersion $r[0]
        } elseif (-not (Test-DescriptionWhole (Get-IPodPath $root 'iPod_Control/Device/SysInfoExtended'))) {
            # an update goes on without it (C7 item 12)
            Say ''
            Say "Windows will ask for permission to read the iPod's description from its disk."
            $null = Invoke-RwClassic @(, $describe) -Elevate -Optional
            if (-not (Test-DescriptionWhole (Join-Path $script:Scratch 'description'))) { Show-NoDescription $root }
        }
    }
    $fresh = $false
    if ($erase) {
        $found = Convert-Classic $found $plan
        $fresh = $true
        $root = ''
        if ($found.Letter -and -not $DryRun) { $root = "$($found.Letter)\" }
    }
    if ($s['view'] -eq 'window') { Put-Description $root }
    if ($root) { Confirm-Room $root }
    if ($dfu -eq 'no') {
        Say ''
        if ($s['content'] -eq 'rockbox') {
            Say "This only updates the files. Rockbox's bootloader, if the iPod has it, starts"
            Say "RockWheel. If the iPod starts Apple's software instead, run this again with"
            Say '-Bootloader.'
        } elseif ($s['view'] -eq 'window') {
            Say "This updates the firmware files. If the iPod then starts Apple's software, run"
            Say "this again with -Bootloader: that puts RockWheel's bootloader in."
        } elseif ($ours) {
            Say 'The bootloader is already installed, so this only updates the firmware files.'
        } else {
            Say "This only updates the firmware files. To put RockWheel's bootloader in later,"
            Say 'run this again with -Bootloader.'
        }
        if ($s['content'] -ne 'rockbox' -and -not $script:Aside) { Say 'Settings, the library and play counts on the iPod are kept.' }
    } elseif ($s['content'] -eq 'rockbox') {
        Say ''
        Say "RockWheel's bootloader replaces Rockbox's: it starts quietly, and Hold starts"
        Say "Apple's software."
    }
    if ($root) {
        Copy-Firmware $root
        Copy-Games $root
    } elseif ($DryRun) {
        Step 'Copying the firmware'
        Say "    Would copy the files of $($script:Model.Firmware) to the iPod"
    }
    if ($dfu -eq 'yes') {
        $script:Resume = "RockWheel's files are on the iPod: to finish, run this again with -Bootloader."
        Eject-Classic $found.Letter -BeforeDfu
        Invoke-ClassicDfu 'install'
        Eject-ClassicAgain
    } else {
        Eject-Classic $found.Letter
    }

    if ($DryRun) {
        Step 'Dry run finished. Nothing was changed.'
        return $true
    }
    Step 'Done'
    if ($fresh -or $dfu -eq 'yes') {
        # after the update mode the iPod has restarted into RockWheel by itself
        if ($dfu -eq 'yes') {
            Say '1. Unplug the iPod.'
        } else {
            Say "1. Unplug the iPod. If it doesn't restart by itself, hold Menu and Select until it does."
        }
        Say '2. Connect it again. It appears in iTunes as an iPod: sync your music from there.'
        Say "   Don't choose Update or Restore in iTunes: Update removes RockWheel's"
        Say '   bootloader, and Restore erases the iPod.'
        Say '3. Unplug it. The library comes in while the progress bar runs.'
        Say ''
        Say 'To start the stock firmware instead, turn the Hold switch on while it boots.'
    } else {
        Say "Unplug the iPod. If it doesn't restart by itself, hold Menu and Select until it does."
    }
    return $true
}

# --- the run -------------------------------------------------------------------

function Invoke-Install {
    $ErrorActionPreference = 'Stop'
    # the names of folders in any alphabet; a console that can't, as the ISE, keeps its own
    try { [Console]::OutputEncoding = [Text.Encoding]::UTF8 } catch { }
    if ($Uninstall -and $Bootloader) { Die "-Uninstall and -Bootloader can't go together." }
    Step 'RockWheel for iPod Video, iPod photo and iPod classic'
    if ($DryRun) { Say 'This is a dry run: nothing on the iPod is changed.' }
    Say 'People run it on iPods with flash cards, SD card adapters and the original hard'
    Say 'drive. Details are in the advanced guide, docs/advanced.md.'

    $script:Work = Join-Path ([IO.Path]::GetTempPath()) ('rockwheel-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Path $script:Work | Out-Null

    # The classic before ipodpatcher, and again once an iPod has been found
    $classicSeen = $false
    if (Test-ClassicConnected) {
        $classicSeen = $true
        if (Invoke-Classic) { return }
    }
    if ($Bootloader) {
        if ($Drive) {
            $named = $Drive.TrimEnd('\').ToUpperInvariant()
            if ($named.Length -eq 1) { $named += ':' }
            Die "-Drive $named isn't an iPod classic."
        }
        Die '-Bootloader is for an iPod classic, and none is connected. Connect it, then run this again.'
    }

    if ($Folders) {
        Step 'Looking for the iPod'
        $disk = Find-IPod
        if (-not $classicSeen -and (Test-ClassicConnected) -and (Invoke-Classic)) { return }
        $letter = Get-IPodVolume $disk
        if (-not $letter) { Die "The iPod's music partition isn't in File Explorer, or RockWheel isn't on it." }
        Put-Folders "$letter\"
        return
    }

    Get-Patcher

    Step 'Looking for the iPod'
    $disk = Find-IPod
    if (-not $classicSeen -and (Test-ClassicConnected) -and (Invoke-Classic)) { return }
    $letter = Get-IPodVolume $disk
    $where = 'PhysicalDrive' + $disk.Index
    if ($letter) { $where = "$letter ($where)" }
    Say "Found $where."
    Say 'Close any File Explorer window on the iPod: Windows will ask for permission to'
    Say "reach the iPod's disk directly."
    $ipod = Read-IPod $disk.Index
    Say "Model: $($ipod.Model), $($ipod.Kind)."
    $script:Model = Select-Model $ipod.Model

    if ($Uninstall) {
        if (-not $ipod.HasBootloader) { Die 'No bootloader is installed on this iPod.' }
        Step 'Removing the bootloader'
        $r = Read-Host 'The iPod will start its stock firmware again. Type yes to go on'
        if ($r -ne 'yes') { Die 'Stopped. Nothing was changed.' }
        Backup-Firmware $disk.Index
        if (-not (Would 'remove the bootloader')) {
            # ipodpatcher answers 0 also when it couldn't remove it
            $res = Invoke-Patcher $disk.Index @(@('--delete-bootloader'), @('--list'))
            if ($res.ExitCode -ne 0 -or $res.Output -match 'Third-party bootloader') {
                Show-PatcherError $res.Output
                Die 'Removing the bootloader failed.'
            }
        }
        if ($letter) { Eject-IPod $letter }
        Say 'Done. The .rockbox folder is still on the iPod and can be deleted from File Explorer.'
        return
    }

    # Windows can't write the Mac's format, and iTunes on Windows formats an
    # iPod as FAT32, which is what RockWheel needs
    if ($ipod.Kind -eq 'macpod' -or -not $letter) {
        Say ''
        if ($ipod.Kind -eq 'macpod') {
            Say "This iPod is Mac-formatted, and RockWheel needs FAT32, which Windows can't make of it here."
        } else {
            Say "The iPod's music partition has no FAT32 file system."
        }
        Say 'Restore it in iTunes on this PC: that formats it as FAT32. RESTORING ERASES'
        Say 'EVERYTHING ON THE IPOD: music, photos and anything else you keep on it. What is'
        Say 'in your iTunes library comes back with a sync; plays and ratings not yet synced'
        Say 'to iTunes are lost, so sync once first. Then run this again.'
        Die 'Stopped. Nothing was changed.'
    }

    Get-ModelFiles
    Test-GameList

    # The bootloader to write: none there yet, or (the photo) Rockbox's v4.0 in
    # place of RockWheel's. Apple's last firmware is checked first, before
    # anything changes.
    $write = -not $ipod.HasBootloader
    if (-not $write -and $script:Model.Target -eq 'ipodcolor' -and $ipod.BootloaderBytes -eq $PhotoReplacedLength) {
        Say ''
        Say 'Windows will ask again, to read the bootloader on the iPod.'
        $write = ((Read-Bootloader $disk.Index $ipod.SectorSize) -eq $PhotoReplaced)
    }
    if ($write) { Test-AppleFirmware $ipod.Version }

    $root = "$letter\"
    Confirm-Room $root
    if (-not $write) {
        Say ''
        Say 'The bootloader is already installed, so this only updates the firmware files.'
        if (-not $script:Aside) { Say 'Settings, the library and play counts on the iPod are kept.' }
    } else {
        if ($ipod.HasBootloader) {
            Say ''
            Say "Rockbox's bootloader v4.0 is on this iPod photo: RockWheel's takes its place."
        }
        Add-Bootloader $disk.Index $ipod.SectorSize
    }
    Copy-Firmware $root
    Copy-Games $root
    Eject-IPod $letter

    if ($DryRun) {
        Step 'Dry run finished. Nothing was changed.'
        return
    }
    Step 'Done'
    if ($write) {
        Say "1. Unplug the iPod. If it doesn't restart by itself, hold Menu and Select until it does."
        Say '2. Connect it again. It appears in iTunes as an iPod: sync your music from there.'
        Say "   Don't choose Restore in iTunes. That erases the iPod and removes RockWheel."
        Say '3. Unplug it. The library comes in while the progress bar runs.'
        Say ''
        if ($script:Model.Target -eq 'ipodcolor') {
            Say 'To start the stock firmware instead, turn the Hold switch on while it boots.'
        } else {
            Say "To start the stock firmware instead, for video, turn the Hold switch on while it boots."
        }
    } else {
        Say "Unplug the iPod. If it doesn't restart by itself, hold Menu and Select until it does."
    }
}

try {
    Invoke-Install
} catch {
    Write-Host ''
    Write-Host "Error: $($_.Exception.Message)" -ForegroundColor Red
} finally {
    if ($script:Work -and (Test-Path -LiteralPath $script:Work)) {
        Remove-Item -LiteralPath $script:Work -Recurse -Force -ErrorAction SilentlyContinue
    }
}
