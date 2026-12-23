#Requires -Version 7.3
# Real Win32 sharing and reparse behavior, using the desktop's production IPC.
param([string] $Engine = "$PSScriptRoot/../_build/default/src/linktext.exe", [string] $Case = '*',
      [switch] $RequireCaseSensitivity, [switch] $RequireSymlinks,
      [switch] $DriveTests, [switch] $LoopbackSmb)
$ErrorActionPreference = 'Stop'
$script:executed = 0
if (-not $IsWindows) { throw 'Run these tests on Windows' }
$Engine = (Resolve-Path -LiteralPath $Engine).Path

function Assert-Condition([bool] $Passed, [string] $Message) {
    if (-not $Passed) { throw $Message }
}

function Read-Frame {
    $line = $process.StandardOutput.ReadLineAsync()
    if (-not $line.Wait(30000)) { throw 'Engine response timed out' }
    if ($null -eq $line.Result) { throw 'Engine closed its output' }
    ConvertFrom-Json -InputObject $line.Result -AsHashtable
}

function Invoke-Engine([string] $Method, [hashtable] $Params = @{}) {
    $request = @{id = 1; method = $Method; params = $Params}
    $process.StandardInput.WriteLine((ConvertTo-Json $request -Depth 6 -Compress))
    do {
        $reply = Read-Frame
        if ($reply.event -eq 'prompt') { throw "Unexpected prompt during $Method" }
    } while ($reply.event)
    if ($reply.error) { throw "$Method failed: $($reply.error.message)" }
    Assert-Condition ($reply.id -eq 1) "Unexpected reply to $Method"
    $reply.result
}

# Keep an unavailable optional capability from setting the script's native
# exit code. Only change empty directories inside this test's own fixture.
function Set-DirectoryCase([string] $Directory, [ValidateSet('enable','disable')] [string] $Mode, [switch] $Probe) {
    $path = [IO.Path]::GetFullPath($Directory)
    Assert-Condition ($path.StartsWith("$base\", [StringComparison]::OrdinalIgnoreCase) -and
        -not (Get-Item -LiteralPath $path -Force).LinkType -and
        [IO.Directory]::GetFileSystemEntries($path).Length -eq 0) "Invalid fixture directory $path"
    $start = [Diagnostics.ProcessStartInfo]::new("$env:SystemRoot\System32\fsutil.exe")
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    foreach ($arg in 'file','setCaseSensitiveInfo',$path,$Mode) { $start.ArgumentList.Add($arg) }
    $tool = [Diagnostics.Process]::Start($start)
    try {
        $result = $tool.StandardOutput.ReadToEnd()
        $tool.WaitForExit()
        if ($Probe) { return $tool.ExitCode -eq 0 }
        Assert-Condition ($tool.ExitCode -eq 0) "Failed to $Mode case sensitivity on $path - $result"
    } finally { $tool.Dispose() }
}

function Test-ReplicaPair([string] $Name, [scriptblock] $Body, [switch] $SensitiveLeft, [switch] $Symlinks) {
    if ($Name -notlike $Case) { return }
    $script:executed++
    $base = [IO.Directory]::CreateTempSubdirectory('velo-win-').FullName
    $left = Join-Path $base left
    $right = Join-Path $base right
    $state = Join-Path $base state
    $process = [Diagnostics.Process]::new()
    $started = $false
    try {
        foreach ($dir in $left, $right, $state) { [void][IO.Directory]::CreateDirectory($dir) }
        if ($SensitiveLeft -and -not (Set-DirectoryCase $left enable -Probe)) {
            if ($RequireCaseSensitivity) { throw "Cannot enable case sensitivity in $left" }
            Write-Warning "SKIP Windows/$Name - fsutil could not enable case sensitivity in $left"
            return
        }
        if ($Symlinks) {
            try { [void][IO.File]::CreateSymbolicLink("$base/probe", 'missing') }
            catch [System.IO.IOException], [UnauthorizedAccessException] {
                if ($RequireSymlinks) { throw }
                Write-Warning "SKIP Windows/$Name - cannot create a symbolic link. $_"
                return
            }
            [IO.File]::Delete("$base/probe")
        }
        $start = $process.StartInfo
        $start.FileName = $Engine
        $start.Arguments = '-ui ipc'
        $start.WorkingDirectory = $base
        $start.UseShellExecute = $false
        $start.CreateNoWindow = $true
        $start.RedirectStandardInput = $true
        $start.RedirectStandardOutput = $true
        $start.StandardInputEncoding = [Text.UTF8Encoding]::new($false)
        $start.StandardOutputEncoding = $start.StandardInputEncoding
        $start.Environment['UNISON'] = $state
        $start.Environment['HOME'] = $base
        $start.Environment['VELO_TEST_ENGINE'] = $Engine
        $started = $process.Start()
        Assert-Condition ((Read-Frame).event -eq 'ready') 'Engine startup failed'
        $null = Invoke-Engine open_profile @{root1 = $left; root2 = $right; prefs = @('log = false')}
        & $Body
        $null = Invoke-Engine quit
        Assert-Condition ($process.WaitForExit(10000) -and $process.ExitCode -eq 0) 'Unclean exit'
        Write-Output "PASS Windows/$Name"
    } finally {
        if ($started -and -not $process.HasExited) {
            $process.Kill()
            $process.WaitForExit()
        }
        $process.Dispose()
        $resolved = (Resolve-Path -LiteralPath $base).Path
        if ($resolved -ne $base -or [IO.Path]::GetDirectoryName($resolved) -ne [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetTempPath()) -or
            [IO.Path]::GetFileName($resolved) -notlike 'velo-win-*' -or (Get-Item -LiteralPath $base).LinkType) {
            throw "Unexpected fixture path $resolved"
        }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}

function Assert-Clean {
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.found_archives -and $scan.items.Count -eq 0) 'Expected a clean rescan with history'
}

function Sync-Change([string] $Direction) {
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items.Count -eq 1 -and $scan.items[0].direction -eq $Direction) "Expected one $Direction update"
    $sync = Invoke-Engine sync
    Assert-Condition ($sync.transferred -eq 1 -and $sync.exit_code -eq 0) 'Transfer failed'
    Assert-Clean
}

Test-ReplicaPair 'case-only' {
    foreach ($root in $left, $right) {
        [void][IO.Directory]::CreateDirectory("$root/Docs")
        [IO.File]::WriteAllText("$root/Docs/Report.pdf", 'original')
    }
    $null = Invoke-Engine scan
    [IO.File]::Move("$left/Docs/Report.pdf", "$left/Docs/report.pdf")
    [IO.Directory]::Move("$left/Docs", "$left/docs")
    Assert-Clean
    [IO.File]::WriteAllText("$left/docs/report.pdf", 'longer contents')
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/Docs/Report.pdf") -ceq 'longer contents') 'Edit lost'
    [IO.File]::WriteAllText("$right/Docs/Report.pdf", 'reverse edit')
    Sync-Change right_to_left
    Assert-Condition ([IO.File]::ReadAllText("$left/docs/report.pdf") -ceq 'reverse edit') 'Reverse edit lost'
    Assert-Condition ((Get-ChildItem -LiteralPath $left).Name -ceq 'docs' -and
        (Get-ChildItem -LiteralPath "$left/docs").Name -ceq 'report.pdf' -and
        (Get-ChildItem -LiteralPath $right).Name -ceq 'Docs' -and
        (Get-ChildItem -LiteralPath "$right/Docs").Name -ceq 'Report.pdf') 'Changed local spelling'
}

# Compare reads file details from directory listings unless openeachfile is
# set. NTFS leaves this name's entry stale after a change through another
# hard link. Fail if that changes, so the preference documentation is revisited.
Test-ReplicaPair 'hardlink-other-name' {
    [IO.File]::WriteAllText("$left/shared.txt", 'original')
    Sync-Change left_to_right
    $null = New-Item -ItemType HardLink -Path "$base/outside.txt" -Target "$left/shared.txt"
    [IO.File]::AppendAllText("$base/outside.txt", ' changed elsewhere')
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items.Count -eq 0) 'The directory listing showed a change made through another hard link'
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $right; prefs = @('log = false', 'openeachfile = true')}
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/shared.txt") -ceq 'original changed elsewhere') 'Change through another hard link lost'
}

# Listings are for the scan before review only. The checks before a copy
# must open each file and see a change made through another hard link.
# A refused folder copy installs nothing.
Test-ReplicaPair 'hardlink-after-compare' {
    [void][IO.Directory]::CreateDirectory("$left/folder")
    [IO.File]::WriteAllText("$left/folder/shared.txt", 'original')
    $null = New-Item -ItemType HardLink -Path "$base/outside.txt" -Target "$left/folder/shared.txt"
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items.Count -eq 1 -and $scan.items[0].direction -eq 'left_to_right') 'Expected one new folder'
    [IO.File]::AppendAllText("$base/outside.txt", ' changed elsewhere')
    $sync = Invoke-Engine sync
    Assert-Condition ($sync.transferred -eq 0 -and $sync.failed.Count -eq 1 -and
        $sync.failed[0].error -match 'modified during synchronization' -and
        -not [IO.Directory]::Exists("$right/folder")) 'Copied a folder whose file changed after Compare'
}

# Both replicas must agree on which files are matched by time and size, also
# if folder names differ in case and however the file details are read.
foreach ($option in 'parallelhash = false', 'parallelhash = true', 'openeachfile = true') {
    Test-ReplicaPair "match-by-time-$($option -replace ' = ', '-')" {
        $time = [DateTime]::UtcNow.AddDays(-3)
        foreach ($file in "$left/Docs/Sub/a.txt", "$right/docs/sub/a.txt") {
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file))
            # Different contents show that the files were not read
            [IO.File]::WriteAllText($file, ($file -clike '*Docs*' ? 'left ' : 'right'))
            [IO.File]::SetLastWriteTimeUtc($file, $time)
        }
        $open = @{root1 = $left; root2 = $right; prefs = @('log = false', 'times = true', 'matchbytime = true', $option)}
        $null = Invoke-Engine open_profile $open
        Assert-Condition ((Invoke-Engine scan).items.Count -eq 0) 'Files with the same time and size were not matched'
        [IO.File]::WriteAllText("$left/Docs/Sub/a.txt", 'edited')
        Sync-Change left_to_right
        Assert-Condition ([IO.File]::ReadAllText("$right/docs/sub/a.txt") -ceq 'edited') 'Edit after a match lost'
    }
}

# Another spelling of a name is not a missing file. These have different times,
# so Compare must read them to find that they are equal.
Test-ReplicaPair 'match-by-time-spelling' {
    $i = 0
    foreach ($file in "$left/Case/Name.txt", "$left/caf$([char]0xe9)/x.txt", "$right/case/name.TXT", "$right/cafe$([char]0x301)/x.txt") {
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file))
        [IO.File]::WriteAllText($file, 'same')
        [IO.File]::SetLastWriteTimeUtc($file, [DateTime]::UtcNow.AddDays(-3 - $i++))
    }
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $right; prefs = @('log = false', 'times = false', 'matchbytime = true')}
    Assert-Condition ((Invoke-Engine scan).items.Count -eq 0) 'Another spelling was taken for a missing file'
}

function Assert-NameProblem($Scan, [string[]] $Fragments) {
    $item = $Scan.items[0]
    Assert-Condition ($Scan.items.Count -eq 1 -and $item.direction -eq 'error' -and
        $Scan.summary.updates_to_do -eq 0) "Expected one blocked name, got $(ConvertTo-Json $Scan.items -Compress -Depth 5)"
    foreach ($fragment in $Fragments) {
        # PowerShell's string comparison can equate NFC and NFD.
        Assert-Condition ($item.problem.Contains($fragment, [StringComparison]::Ordinal)) "Missing '$fragment' in $($item.problem)"
    }
    $sync = Invoke-Engine sync
    Assert-Condition ($sync.transferred -eq 0 -and $sync.skipped -eq 1 -and $sync.exit_code -ne 0) 'Unsafe item transferred'
}

foreach ($suffix in '.', ' ') {
    Test-ReplicaPair "name-trailing-$([int][char]$suffix)" {
        $name = "notes$suffix"
        $file = "\\?\$left\$name"
        [IO.File]::WriteAllText($file, 'original')
        try {
            Assert-NameProblem (Invoke-Engine scan) @("'$name'", 'Windows', 'Rename')
            Assert-Condition ([IO.Directory]::GetFileSystemEntries($right).Length -eq 0) 'Created a trimmed name'
        } finally { [IO.File]::Move($file, "$left/notes.txt") }
        Sync-Change left_to_right
        Assert-Condition ([IO.File]::ReadAllText("$right/notes.txt") -ceq 'original') 'Renamed file lost'
    }
}

$nfc = "caf$([char]0xe9).txt"
$nfd = "cafe$([char]0x301).txt"

Test-ReplicaPair 'name-normalization' {
    foreach ($root in $left, $right) { [IO.File]::WriteAllText("$root/$nfc", 'original') }
    $null = Invoke-Engine scan
    [IO.File]::WriteAllText("$left/$nfd", 'second')
    [IO.File]::WriteAllText("$right/$nfc", 'edited on right')
    Assert-NameProblem (Invoke-Engine scan) @($nfc, $nfd, 'U+0065', 'U+00E9', 'Rename')
    Assert-Condition ([IO.File]::ReadAllText("$left/$nfc") -ceq 'original' -and
        [IO.File]::ReadAllText("$left/$nfd") -ceq 'second' -and
        [IO.File]::ReadAllText("$right/$nfc") -ceq 'edited on right') 'A collision lost data'
    [IO.File]::Move("$left/$nfd", "$left/second.txt")
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items.Count -eq 2 -and $scan.summary.updates_to_do -eq 2) 'Lost history on retry'
    Assert-Condition ((Invoke-Engine sync).transferred -eq 2) 'Retry failed'
    Assert-Clean
    Assert-Condition ([IO.File]::ReadAllText("$left/$nfc") -ceq 'edited on right' -and
        [IO.File]::ReadAllText("$right/second.txt") -ceq 'second') 'Wrong retry direction'
}

Test-ReplicaPair 'name-independent-sibling' {
    [IO.File]::WriteAllText("$left/$nfc", 'first')
    [IO.File]::WriteAllText("$left/$nfd", 'second')
    [IO.File]::WriteAllText("$left/safe", 'independent')
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items.Count -eq 2 -and $scan.summary.updates_to_do -eq 1) 'Expected one independent copy'
    $sync = Invoke-Engine sync
    Assert-Condition ($sync.transferred -eq 1 -and $sync.skipped -eq 1 -and
        [IO.Directory]::GetFileSystemEntries($right).Length -eq 1 -and
        [IO.File]::ReadAllText("$right/safe") -ceq 'independent') 'Wrong sibling transferred'
    Assert-NameProblem (Invoke-Engine scan) @($nfc, $nfd)
}

Test-ReplicaPair 'name-fold' {
    # Deseret upper and lower case are distinct on NTFS but fold together in Unicode 16.
    $upper = [char]::ConvertFromUtf32(0x10400) + '.txt'
    $lower = [char]::ConvertFromUtf32(0x10428) + '.txt'
    [IO.File]::WriteAllText("$right/$upper", 'upper')
    [IO.File]::WriteAllText("$right/$lower", 'lower')
    Assert-NameProblem (Invoke-Engine scan) @($upper, $lower, 'U+10400', 'U+10428')
    Assert-Condition ([IO.Directory]::GetFileSystemEntries($left).Length -eq 0) 'Copied ambiguous files'
    [IO.File]::Move("$right/$lower", "$right/lower.txt")
    $null = Invoke-Engine scan
    Assert-Condition ((Invoke-Engine sync).transferred -eq 2) 'Fold retry failed'
    Assert-Clean
    Assert-Condition ([IO.File]::ReadAllText("$left/$upper") -ceq 'upper' -and
        [IO.File]::ReadAllText("$left/lower.txt") -ceq 'lower') 'Fold retry lost data'
}

Test-ReplicaPair 'name-nested-replacement' {
    foreach ($root in $left, $right) { [IO.File]::WriteAllText("$root/tree", 'original') }
    $null = Invoke-Engine scan
    [IO.File]::Delete("$left/tree")
    [void][IO.Directory]::CreateDirectory("$left/tree")
    [IO.File]::WriteAllText("$left/tree/$nfc", 'first')
    [IO.File]::WriteAllText("$left/tree/$nfd", 'second')
    [IO.File]::WriteAllText("$left/tree/safe", 'sibling')
    Assert-NameProblem (Invoke-Engine scan) @("tree/$nfc", "tree/$nfd")
    Assert-Condition ([IO.File]::ReadAllText("$right/tree") -ceq 'original') 'Installed partial directory'
    [IO.File]::Move("$left/tree/$nfd", "$left/tree/second.txt")
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/tree/$nfc") -ceq 'first' -and
        [IO.File]::ReadAllText("$right/tree/second.txt") -ceq 'second' -and
        [IO.File]::ReadAllText("$right/tree/safe") -ceq 'sibling') 'Incomplete replacement'
}

Test-ReplicaPair 'name-after-review' {
    [IO.File]::WriteAllText("$left/$nfd", 'source')
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items[0].direction -eq 'left_to_right') 'Expected a copy'
    [IO.File]::WriteAllText("$right/$nfc", 'late edit')
    $sync = Invoke-Engine sync
    Assert-Condition ($sync.transferred -eq 0 -and $sync.failed.Count -eq 1 -and
        $sync.failed[0].error.Contains($nfc)) 'Accepted a new NFC target'
    Assert-Condition ([IO.File]::ReadAllText("$right/$nfc") -ceq 'late edit') 'Overwrote a new NFC target'
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items.Count -eq 1 -and $scan.items[0].is_conflict) 'Expected conflict on retry'
    [IO.File]::Move("$right/$nfc", "$base/saved")
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/$nfc") -ceq 'source') 'Expected NFC creation'
    [IO.File]::WriteAllText("$right/$nfc", 'reverse edit')
    Sync-Change right_to_left
    Assert-Condition ([IO.File]::ReadAllText("$left/$nfd") -ceq 'reverse edit') 'Changed existing NFD spelling'
}

Test-ReplicaPair 'name-late-decomposed' {
    [IO.File]::WriteAllText("$left/$nfc", 'source')
    $null = Invoke-Engine scan
    [IO.File]::WriteAllText("$right/$nfd", 'new destination')
    $sync = Invoke-Engine sync
    Assert-Condition ($sync.transferred -eq 0 -and $sync.failed.Count -eq 1 -and
        $sync.failed[0].error.Contains($nfd)) 'Accepted late decomposed name'
    Assert-Condition (-not [IO.File]::Exists("$right/$nfc") -and
        [IO.File]::ReadAllText("$right/$nfd") -ceq 'new destination') 'Created a duplicate'
    [IO.File]::Move("$right/$nfd", "$base/saved")
    Sync-Change left_to_right
}

Test-ReplicaPair 'name-restricted-path' {
    foreach ($name in $nfc, $nfd) {
        [void][IO.Directory]::CreateDirectory("$left/$name")
        [IO.File]::WriteAllText("$left/$name/child", $name)
    }
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $right; prefs = @('log = false', "path = $nfc/child")}
    Assert-NameProblem (Invoke-Engine scan) @($nfc, $nfd)
    Assert-Condition ([IO.Directory]::GetFileSystemEntries($right).Length -eq 0) 'Created an ambiguous parent'
    [IO.Directory]::Move("$left/$nfd", "$left/other")
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/$nfc/child").Equals($nfc)) 'Wrong restricted path'
}

Test-ReplicaPair 'name-atomic' {
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $right; prefs = @('log = false', 'atomic = Path tree')}
    foreach ($root in $left, $right) { [void][IO.Directory]::CreateDirectory("$root/tree") }
    [IO.File]::WriteAllText("$left/tree/$nfc", 'one')
    [IO.File]::WriteAllText("$left/tree/$nfd", 'two')
    [IO.File]::WriteAllText("$right/tree/safe", 'original')
    Assert-NameProblem (Invoke-Engine scan) @("tree/$nfc", "tree/$nfd")
    Assert-Condition ([IO.File]::ReadAllText("$right/tree/safe") -ceq 'original') 'Changed atomic directory'
}

Test-ReplicaPair 'name-long-composed' {
    $name = 'é' * 130
    [IO.File]::WriteAllText("$left/$name", 'valid')
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/$name") -ceq 'valid') 'Overlong alternate spelling blocked valid name'
}

Test-ReplicaPair 'name-exact-root' {
    $dest = "$base/$nfd"
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $dest; prefs = @('log = false')}
    [IO.File]::WriteAllText("$left/child", 'original')
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$dest/child") -ceq 'original' -and
        -not [IO.Directory]::Exists("$base/$nfc")) 'Changed the configured root spelling'
}

Test-ReplicaPair 'name-type-change' {
    foreach ($root in $left, $right) { [IO.File]::WriteAllText("$root/$nfd", 'original') }
    $null = Invoke-Engine scan
    [IO.File]::Delete("$left/$nfd")
    [void][IO.Directory]::CreateDirectory("$left/$nfd")
    [IO.File]::WriteAllText("$left/$nfd/child", 'replacement')
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/$nfd/child") -ceq 'replacement' -and
        -not [IO.Directory]::Exists("$right/$nfc")) 'Replaced the wrong spelling'
}

Test-ReplicaPair 'long-path' {
    $sub = ('directory-' * 12) + '/' + ('nested-' * 18) + '/Résumé'
    [void][IO.Directory]::CreateDirectory("$left/$sub")
    [IO.File]::WriteAllText("$left/$sub/marker.txt", 'initial')
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/$sub/marker.txt") -ceq 'initial') 'Long copy failed'
    [IO.File]::WriteAllText("$right/$sub/marker.txt", 'edited on right')
    Sync-Change right_to_left
    Assert-Condition ([IO.File]::ReadAllText("$left/$sub/marker.txt") -ceq 'edited on right') 'Long update failed'
    [IO.File]::Delete("$left/$sub/marker.txt")
    Sync-Change left_to_right
    Assert-Condition (-not [IO.File]::Exists("$right/$sub/marker.txt")) 'Long deletion failed'
}

Test-ReplicaPair 'staging-readonly-source' {
    foreach ($root in $left, $right) { [IO.File]::WriteAllText("$root/item", 'original') }
    $null = Invoke-Engine scan
    [IO.File]::WriteAllText("$left/item", 'read-only update')
    [IO.File]::SetAttributes("$left/item", 'ReadOnly')
    Sync-Change left_to_right
    Assert-Condition ((Get-Item -LiteralPath "$right/item").IsReadOnly -and
        [IO.File]::ReadAllText("$right/item") -ceq 'read-only update') 'Lost source read-only bit'
    [IO.File]::SetAttributes("$left/item", 'Normal')
    [IO.File]::WriteAllText("$left/item", 'writable again')
    Sync-Change left_to_right
    Assert-Condition (-not (Get-Item -LiteralPath "$right/item").IsReadOnly -and
        [IO.File]::ReadAllText("$right/item") -ceq 'writable again') 'Failed to clear the read-only bit'
}

Test-ReplicaPair 'staging-inherit-mode' {
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $right; prefs = @('log = false', 'perms = 0')}
    foreach ($root in $left, $right) { [IO.File]::WriteAllText("$root/item", 'original') }
    [IO.File]::SetAttributes("$right/item", 'ReadOnly')
    $null = Invoke-Engine scan
    [IO.File]::WriteAllText("$left/item", 'new content')
    Sync-Change left_to_right
    Assert-Condition ((Get-Item -LiteralPath "$right/item").IsReadOnly -and
        [IO.File]::ReadAllText("$right/item") -ceq 'new content') 'Lost unsynchronised destination permissions'
}

Test-ReplicaPair 'locked-destination' {
    foreach ($root in $left, $right) { [IO.File]::WriteAllText("$root/held.txt", 'original') }
    $null = Invoke-Engine scan
    [IO.File]::WriteAllText("$left/held.txt", 'pending edit')
    $null = Invoke-Engine scan
    $handle = [IO.File]::Open("$right/held.txt", 'Open', 'Read', 'Read')
    try {
        $sync = Invoke-Engine sync
        Assert-Condition ($sync.transferred -eq 0 -and $sync.failed.Count -eq 1 -and
            $sync.failed[0].path -eq 'held.txt') 'Locked destination reported success'
        Assert-Condition ($sync.failed[0].error -match 'Close any application') 'Missing retry guidance'
        Assert-Condition ([IO.File]::ReadAllText("$right/held.txt") -ceq 'original') 'Original lost'
    } finally { $handle.Dispose() }
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/held.txt") -ceq 'pending edit' -and
        [IO.Directory]::GetFileSystemEntries($right).Length -eq 1) 'Wrong bytes or leftover staging file'
}

Test-ReplicaPair 'junction-scan' {
    $outside = [IO.Directory]::CreateDirectory("$base/outside").FullName
    [IO.File]::WriteAllText("$outside/marker.txt", 'outside')
    $link = Join-Path $left portal
    $null = New-Item -ItemType Junction -Path $link -Target $outside
    try {
        $scan = Invoke-Engine scan
        Assert-Condition ($scan.items.Count -eq 1 -and $scan.items[0].direction -eq 'error' -and
            $scan.items[0].problem -match 'junction') "Expected a junction error, got $(ConvertTo-Json $scan.items -Depth 5 -Compress)"
        Assert-Condition ($scan.summary.updates_to_do -eq 0) 'Junction offered for propagation'
    } finally { [IO.Directory]::Delete($link) }
}

Test-ReplicaPair 'junction-replaces-archived-file' {
    foreach ($root in $left, $right) { [IO.File]::WriteAllText("$root/item", 'same') }
    Assert-Condition ((Invoke-Engine scan).items.Count -eq 0) 'Expected matching files'
    $outside = [IO.Directory]::CreateDirectory("$base/outside").FullName
    [IO.File]::WriteAllText("$outside/marker", 'untouched')
    $link = Join-Path $left item
    [IO.File]::Delete($link)
    $null = New-Item -ItemType Junction -Path $link -Target $outside
    try {
        $scan = Invoke-Engine scan
        Assert-Condition ($scan.found_archives -and $scan.items.Count -eq 1 -and
            $scan.items[0].problem -match 'junction' -and $scan.summary.updates_to_do -eq 0) 'Archived file bypassed junction check'
    } finally { [IO.Directory]::Delete($link) }
}

Test-ReplicaPair 'junction-after-review' {
    $outside = [IO.Directory]::CreateDirectory("$base/outside").FullName
    [void][IO.Directory]::CreateDirectory("$left/sub")
    [void][IO.Directory]::CreateDirectory("$right/sub")
    $null = Invoke-Engine scan
    [IO.File]::WriteAllText("$left/sub/marker.txt", 'pending')
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items[0].path -eq 'sub/marker.txt') 'Expected a pending child'
    $link = Join-Path $right sub
    [IO.Directory]::Delete($link)
    $null = New-Item -ItemType Junction -Path $link -Target $outside
    try {
        $sync = Invoke-Engine sync
        Assert-Condition ([IO.Directory]::GetFileSystemEntries($outside).Length -eq 0) 'Wrote through a replacement junction'
        Assert-Condition ($sync.transferred -eq 0 -and $sync.failed.Count -eq 1 -and
            $sync.failed[0].error -match 'junction') 'Expected transfer failure'
    } finally { [IO.Directory]::Delete($link) }
    [void][IO.Directory]::CreateDirectory($link)
    Sync-Change left_to_right
}

Test-ReplicaPair 'junction-source-tree' {
    $link = Join-Path $left 'new/child'
    [void][IO.Directory]::CreateDirectory($link)
    [IO.File]::WriteAllText("$link/file.txt", 'same bytes')
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items[0].path -eq 'new') 'Expected a pending directory copy'
    $outside = Join-Path $base outside
    [IO.Directory]::Move($link, $outside)
    $null = New-Item -ItemType Junction -Path $link -Target $outside
    try {
        $sync = Invoke-Engine sync
        Assert-Condition ($sync.failed.Count -eq 1 -and $sync.failed[0].error -match 'junction' -and
            [IO.Directory]::GetFileSystemEntries($right).Length -eq 0) 'Staged or installed a partial tree'
        Assert-Condition ([IO.File]::ReadAllText("$outside/file.txt") -ceq 'same bytes') 'Changed junction target'
    } finally { [IO.Directory]::Delete($link) }
    [IO.Directory]::Move($outside, $link)
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/new/child/file.txt") -ceq 'same bytes') 'Lost child after retry'
}

Test-ReplicaPair 'junction-deletion' {
    foreach ($root in $left, $right) {
        [void][IO.Directory]::CreateDirectory("$root/sub")
        [IO.File]::WriteAllText("$root/sub/file.txt", 'keep')
        [IO.File]::WriteAllText("$root/sub/other.txt", 'other')
    }
    $null = Invoke-Engine scan
    [IO.File]::Delete("$left/sub/file.txt")
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items[0].is_deletion) 'Expected a pending deletion'
    $link = Join-Path $right sub
    $outside = Join-Path $base outside
    [IO.Directory]::Move($link, $outside)
    $null = New-Item -ItemType Junction -Path $link -Target $outside
    try {
        $sync = Invoke-Engine sync
        Assert-Condition ($sync.failed.Count -eq 1 -and $sync.failed[0].error -match 'junction' -and
            [IO.File]::ReadAllText("$outside/file.txt") -ceq 'keep') 'Deleted through a replacement junction'
        $scan = Invoke-Engine scan
        Assert-Condition ($scan.items[0].problem -match 'junction' -and $scan.summary.updates_to_do -eq 0) 'Unsafe deletion on rescan'
    } finally { [IO.Directory]::Delete($link) }
    [IO.Directory]::Move($outside, $link)
    Sync-Change left_to_right
    Assert-Condition (-not [IO.File]::Exists("$right/sub/file.txt")) 'Failed to retry deletion'
}

function Get-ArchiveSnapshot {
    $archives = @(Get-ChildItem -LiteralPath $state -File -Filter 'ar*' | Sort-Object Name)
    Assert-Condition ($archives.Count -eq 2) 'Expected both main archives'
    ($archives | ForEach-Object { $_.Name + (Get-FileHash -LiteralPath $_.FullName).Hash }) -join ','
}

function Assert-RootFailure([string] $Method, [string] $Root, [string] $Reason = '') {
    try {
        $result = Invoke-Engine $Method
    } catch {
        $message = $_.Exception.Message
        if ($message -notmatch 'replica root' -or $message -notmatch 'restore' -or $message -notmatch $Reason -or
            -not $message.Replace('\', '/').Contains($Root.Replace('\', '/'))) { throw }
        return
    }
    throw "Expected a root error on $Method, got $(ConvertTo-Json $result -Depth 5 -Compress)"
}

foreach ($swap in 'missing', 'replaced') {
    Test-ReplicaPair "root-$swap-before-first-compare" {
        [IO.File]::WriteAllText("$left/item.txt", 'pending')
        [IO.Directory]::Move($right, "$base/saved")
        if ($swap -eq 'replaced') { [void][IO.Directory]::CreateDirectory($right) }
        Assert-RootFailure scan $right
        Assert-Condition (@(Get-ChildItem -LiteralPath $state -File -Filter 'ar*').Count -eq 0) 'Committed first scan'
        if ($swap -eq 'replaced') { [IO.Directory]::Move($right, "$base/replacement") }
        [IO.Directory]::Move("$base/saved", $right)
        Sync-Change left_to_right
    }
    foreach ($phase in 'compare', 'reopen', 'copy', 'delete-source', 'delete-target') {
        Test-ReplicaPair "root-$swap-$phase" {
            foreach ($root in $left, $right) {
                [IO.File]::WriteAllText("$root/keep.txt", 'keep')
                [IO.File]::WriteAllText("$root/item.txt", 'original')
            }
            $null = Invoke-Engine scan
            $victim = if ($phase -eq 'delete-source') { $left } else { $right }
            $saved = Join-Path $base saved
            $deleting = $phase -like 'delete-*'
            $review = $deleting -or $phase -eq 'copy'
            if ($review) {
                if ($deleting) { [IO.File]::Delete("$left/item.txt") }
                else { [IO.File]::WriteAllText("$left/new.txt", 'pending') }
                $scan = Invoke-Engine scan
                Assert-Condition ($scan.items.Count -eq 1 -and $scan.items[0].direction -eq 'left_to_right' -and
                    [bool] $scan.items[0].is_deletion -eq $deleting) 'Unexpected review'
            }
            $before = Get-ArchiveSnapshot
            [IO.Directory]::Move($victim, $saved)
            if ($swap -eq 'replaced') {
                [void][IO.Directory]::CreateDirectory($victim)
                [IO.File]::WriteAllText("$victim/unrelated.txt", 'unrelated')
                if ($phase -eq 'delete-target') { [IO.File]::Copy("$saved/item.txt", "$victim/item.txt") }
            }
            if ($phase -eq 'reopen') {
                $null = Invoke-Engine open_profile @{root1 = $left; root2 = $right; prefs = @('log = false')}
            }
            if ($review) { Assert-RootFailure sync $victim }
            Assert-RootFailure scan $victim
            Assert-Condition ((Get-ArchiveSnapshot) -ceq $before) 'Changed sync history'
            if ($swap -eq 'replaced') {
                Assert-Condition ([IO.File]::ReadAllText("$victim/unrelated.txt") -ceq 'unrelated' -and
                    -not [IO.File]::Exists("$victim/new.txt")) 'Changed replacement folder'
                if ($phase -eq 'delete-target') {
                    Assert-Condition ([IO.File]::ReadAllText("$victim/item.txt") -ceq 'original') 'Deleted from replacement'
                }
                [IO.Directory]::Move($victim, "$base/unrelated")
            }
            Assert-Condition (-not [IO.Directory]::Exists($victim)) 'Recreated missing root'
            [IO.Directory]::Move($saved, $victim)
            Assert-Condition ([IO.File]::ReadAllText("$right/item.txt") -ceq 'original' -and
                [IO.File]::ReadAllText("$left/keep.txt") -ceq 'keep' -and
                [IO.File]::ReadAllText("$right/keep.txt") -ceq 'keep') 'Lost original data'
            if ($review) { Sync-Change left_to_right } else { Assert-Clean }
        }
    }
}

Test-ReplicaPair 'root-staged-recovery' {
    foreach ($root in $left, $right) { [IO.File]::WriteAllText("$root/item.txt", 'original') }
    $null = Invoke-Engine scan
    $before = Get-ArchiveSnapshot
    foreach ($file in Get-ChildItem -LiteralPath $state -File -Filter 'ar*') {
        [IO.File]::Copy($file.FullName, (Join-Path $state ('tm' + $file.Name.Substring(2))))
    }
    [IO.Directory]::Move($right, "$base/saved")
    [void][IO.Directory]::CreateDirectory($right)
    [IO.File]::WriteAllText("$right/item.txt", 'original')
    Assert-RootFailure scan $right
    Assert-Condition ((Get-ArchiveSnapshot) -ceq $before -and
        @(Get-ChildItem -LiteralPath $state -File -Filter 'tm*').Count -eq 2) 'Consumed staged archives'
    [IO.Directory]::Move($right, "$base/unrelated")
    [IO.Directory]::Move("$base/saved", $right)
    Assert-Clean
    Assert-Condition (@(Get-ChildItem -LiteralPath $state -File -Filter 'tm*').Count -eq 0) 'Failed recovery'
}

Test-ReplicaPair 'root-junction' {
    $null = Invoke-Engine scan
    [IO.File]::WriteAllText("$left/item", 'pending')
    $null = Invoke-Engine scan
    $before = Get-ArchiveSnapshot
    [IO.Directory]::Move($right, "$base/saved")
    # Even a junction pointing to the original directory must be refused.
    $null = New-Item -ItemType Junction -Path $right -Target "$base/saved"
    try {
        Assert-RootFailure sync $right 'junction'
        Assert-RootFailure scan $right 'junction'
        Assert-Condition ((Get-ArchiveSnapshot) -ceq $before -and
            -not [IO.File]::Exists("$base/saved/item")) 'Synced through a root junction'
    } finally { [IO.Directory]::Delete($right) }
    [IO.Directory]::Move("$base/saved", $right)
    Sync-Change left_to_right
}

Test-ReplicaPair 'root-file' {
    foreach ($dir in $left, $right) { [IO.File]::WriteAllText("$dir/item", 'initial') }
    $null = Invoke-Engine open_profile @{root1 = "$left/item"; root2 = "$right/item"; prefs = @('log = false')}
    $null = Invoke-Engine scan
    [IO.File]::WriteAllText("$left/item", 'longer edit')
    Sync-Change left_to_right
    [IO.File]::WriteAllText("$right/item", 'reverse')
    Sync-Change right_to_left
    Assert-Condition ([IO.File]::ReadAllText("$left/item") -ceq 'reverse') 'File root update failed'
}

Test-ReplicaPair 'root-first-copy' {
    [IO.Directory]::Delete($right)
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $right; prefs = @('log = false')}
    [IO.File]::WriteAllText("$left/item.txt", 'original')
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/item.txt") -ceq 'original') 'First copy failed'
    [IO.Directory]::Move($right, "$base/saved")
    Assert-RootFailure scan $right
    [IO.Directory]::Move("$base/saved", $right)
    Assert-Clean
}

Test-ReplicaPair 'root-intentionally-empty' {
    foreach ($root in $left, $right) { [IO.File]::WriteAllText("$root/item.txt", 'original') }
    $null = Invoke-Engine scan
    [IO.File]::Delete("$left/item.txt")
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items.Count -eq 1 -and $scan.items[0].is_deletion -and
        $scan.dangerous_paths.Count -gt 0) 'Expected normal big deletion review'
    [IO.File]::WriteAllText("$left/item.txt", 'original')
    Assert-Clean
}

function Open-ExactPair {
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $right; prefs = @('log = false', 'ignorecase = false')}
}

function Assert-CaseFailure([string] $Method, [string] $Directory) {
    try { $result = Invoke-Engine $Method } catch {
        $message = $_.Exception.Message.Replace('\', '/')
        if ($message -notmatch 'ignorecase = false' -or $message -notmatch 'case-sensitive' -or
            -not $message.Contains($Directory.Replace('\', '/'))) { throw }
        return
    }
    throw "Expected a case sensitivity error on $Method, got $(ConvertTo-Json $result -Compress -Depth 4)"
}

function Write-CaseVariants([string] $Directory) {
    [IO.File]::WriteAllText("$Directory/A.txt", 'upper')
    [IO.File]::WriteAllText("$Directory/a.txt", 'lowercase')
    Assert-Condition ([IO.File]::ReadAllText("$Directory/A.txt") -ceq 'upper' -and
        [IO.File]::ReadAllText("$Directory/a.txt") -ceq 'lowercase') "Case sensitivity unavailable in $Directory"
}

Test-ReplicaPair 'sensitivity-ordinary' {
    Open-ExactPair
    [IO.File]::WriteAllText("$left/original", 'safe')
    Assert-CaseFailure scan $base
    Assert-Condition ([IO.Directory]::GetFileSystemEntries($right).Length -eq 0 -and
        [IO.Directory]::GetFiles($state, 'ar*').Length -eq 0) 'Committed incompatible case settings'
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $right; prefs = @('log = false')}
    Sync-Change left_to_right
}

Test-ReplicaPair 'sensitivity-default' -SensitiveLeft {
    Write-CaseVariants $left
    Assert-NameProblem (Invoke-Engine scan) @('A.txt', 'a.txt')
    Assert-Condition ([IO.Directory]::GetFileSystemEntries($right).Length -eq 0) 'Copied a colliding name'
    [IO.File]::Move("$left/a.txt", "$left/other.txt")
    $null = Invoke-Engine scan
    Assert-Condition ((Invoke-Engine sync).transferred -eq 2) 'Could not retry after rename'
    Assert-Clean
    [IO.File]::Move("$left/A.txt", "$left/a.txt")
    Assert-Clean
    [IO.File]::WriteAllText("$right/A.txt", 'edited on ordinary side')
    Sync-Change right_to_left
    Assert-Condition ([IO.File]::ReadAllText("$left/a.txt") -ceq 'edited on ordinary side' -and
        -not [IO.File]::Exists("$left/A.txt")) 'Wrong spelling after rename'
}

Test-ReplicaPair 'sensitivity-exact' -SensitiveLeft {
    Set-DirectoryCase $right enable
    Open-ExactPair
    Write-CaseVariants $left
    $scan = Invoke-Engine scan
    Assert-Condition ($scan.items.Count -eq 2 -and (Invoke-Engine sync).transferred -eq 2) 'Expected two copies'
    Assert-Clean
    [IO.File]::WriteAllText("$right/A.txt", 'changed upper')
    Sync-Change right_to_left
    [IO.File]::Delete("$left/a.txt")
    Sync-Change left_to_right
    foreach ($dir in $left, $right) {
        Assert-Condition ([IO.File]::ReadAllText("$dir/A.txt") -ceq 'changed upper' -and
            -not [IO.File]::Exists("$dir/a.txt")) 'Wrong sibling edited or deleted'
    }
    [IO.File]::Move("$left/A.txt", "$left/a.txt")
    $null = Invoke-Engine scan
    $sync = Invoke-Engine sync @{confirm_big_deletes = $true}
    Assert-Condition ($sync.exit_code -eq 0 -and [IO.File]::ReadAllText("$right/a.txt") -ceq 'changed upper' -and
        -not [IO.File]::Exists("$right/A.txt")) 'Case-only rename failed'
    Assert-Clean
}

foreach ($transport in 'local', 'peer') {
    Test-ReplicaPair "sensitivity-mixed-$transport" -SensitiveLeft {
        [void][IO.Directory]::CreateDirectory("$left/tree")
        Write-CaseVariants "$left/tree"
        if ($transport -eq 'peer') {
            # Reuse the production CLI test's SSH shim to launch a real server on pipes.
            $shim = (Resolve-Path -LiteralPath "$PSScriptRoot/../_build/default/test/resilience_tests.exe").Path
            $null = Invoke-Engine open_profile @{root1 = $left; root2 = "ssh://production/$right";
                prefs = @('log = false', 'ignorecase = false', "sshcmd = $shim")}
        } else { Open-ExactPair }
        Assert-CaseFailure scan $right
        Assert-Condition ([IO.Directory]::GetFileSystemEntries($right).Length -eq 0 -and
            [IO.Directory]::GetFiles($state, 'ar*').Length -eq 0) 'Installed or archived an incomplete tree'
        Set-DirectoryCase $right enable
        Sync-Change left_to_right
        Assert-Condition ([IO.File]::ReadAllText("$right/tree/A.txt") -ceq 'upper' -and
            [IO.File]::ReadAllText("$right/tree/a.txt") -ceq 'lowercase') 'Nested files collapsed'
    }
}

Test-ReplicaPair 'sensitivity-missing-target' -SensitiveLeft {
    [IO.Directory]::Delete($right)
    Open-ExactPair
    Write-CaseVariants $left
    Assert-CaseFailure scan $base
    Assert-Condition (-not [IO.Directory]::Exists($right)) 'Created an incompatible destination'
    [void][IO.Directory]::CreateDirectory($right)
    Set-DirectoryCase $right enable
    $null = Invoke-Engine scan
    Assert-Condition ((Invoke-Engine sync).transferred -eq 2) 'Expected both files after preparing destination'
    Assert-Clean
}

function New-StagingTrees {
    # Both replicas share a process. Cover either archive hash in the temp suffix.
    $archives = @(Get-ChildItem -LiteralPath $state -File -Filter 'ar*')
    Assert-Condition ($archives.Count -eq 2) 'Expected both staging suffixes'
    foreach ($archive in $archives) {
        [IO.Directory]::CreateDirectory("$right/.unison.tree.$($archive.Name.Substring(2)).unison.tmp").FullName
    }
}

Test-ReplicaPair 'staging-order' {
    [void][IO.Directory]::CreateDirectory("$left/tree")
    foreach ($name in 'first','middle','third') { [IO.File]::WriteAllText("$left/tree/$name", $name) }
    $null = Invoke-Engine scan
    foreach ($dir in New-StagingTrees) {
        foreach ($name in 'before','second','zz') { [IO.File]::WriteAllText("$dir/$name", 'stale') }
    }
    $sync = Invoke-Engine sync
    Assert-Condition ($sync.transferred -eq 1 -and $sync.exit_code -eq 0) 'Resumed tree copy failed'
    Assert-Condition ([IO.Directory]::GetFileSystemEntries("$right/tree").Length -eq 3) 'Wrong number of staged children'
    foreach ($name in 'first','middle','third') {
        Assert-Condition ([IO.File]::ReadAllText("$right/tree/$name") -ceq $name) "Lost staged file $name"
    }
    Assert-Clean
}

Test-ReplicaPair 'sensitivity-staging-ambiguous' -SensitiveLeft {
    Set-DirectoryCase $right enable
    [void][IO.Directory]::CreateDirectory("$left/tree")
    [IO.File]::WriteAllText("$left/tree/A.txt", 'reviewed')
    $null = Invoke-Engine scan
    $before = Get-ArchiveSnapshot
    $staging = New-StagingTrees
    foreach ($dir in $staging) { [IO.File]::WriteAllText("$dir/a.txt", 'stale') }
    $message = ''
    try { $null = Invoke-Engine sync } catch { $message = $_.Exception.Message }
    Assert-Condition ($message -match 'ambiguous staged entry' -and -not [IO.Directory]::Exists("$right/tree") -and
        (Get-ArchiveSnapshot) -ceq $before) "Expected a blocked staging collision, got $message"
    foreach ($dir in $staging) { [IO.File]::Delete("$dir/a.txt") }
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/tree/A.txt") -ceq 'reviewed') 'Wrong staged version installed'
}

Test-ReplicaPair 'sensitivity-staging' -SensitiveLeft {
    Set-DirectoryCase $right enable
    Open-ExactPair
    [void][IO.Directory]::CreateDirectory("$left/tree")
    Write-CaseVariants "$left/tree"
    $null = Invoke-Engine scan
    $before = Get-ArchiveSnapshot
    $staging = New-StagingTrees
    foreach ($dir in $staging) { Set-DirectoryCase $dir disable }
    Assert-CaseFailure sync "$right/.unison.tree."
    Assert-Condition (-not [IO.Directory]::Exists("$right/tree") -and (Get-ArchiveSnapshot) -ceq $before) 'Installed incompatible staging tree'
    foreach ($dir in $staging) { Set-DirectoryCase $dir enable }
    Sync-Change left_to_right
    Assert-Condition ([IO.File]::ReadAllText("$right/tree/A.txt") -ceq 'upper' -and
        [IO.File]::ReadAllText("$right/tree/a.txt") -ceq 'lowercase') 'Staging retry lost data'
}

foreach ($phase in 'compare','copy','delete-source') {
    Test-ReplicaPair "sensitivity-nested-$phase" -SensitiveLeft {
        Set-DirectoryCase $right enable
        Open-ExactPair
        foreach ($dir in $left, $right) {
            [void][IO.Directory]::CreateDirectory("$dir/sub")
            if ($phase -eq 'delete-source') { [IO.File]::WriteAllText("$dir/sub/A.txt", 'original') }
        }
        $null = Invoke-Engine scan
        if ($phase -eq 'delete-source') {
            $victim = "$left/sub"
            [IO.File]::Delete("$victim/A.txt")
        } else {
            $victim = "$right/sub"
            [IO.File]::WriteAllText("$left/sub/A.txt", 'original')
        }
        if ($phase -ne 'compare') {
            $scan = Invoke-Engine scan
            Assert-Condition ($scan.items.Count -eq 1 -and $scan.items[0].path -ceq 'sub/A.txt') 'Expected reviewed child'
        }
        $before = Get-ArchiveSnapshot
        Set-DirectoryCase $victim disable
        if ($phase -ne 'compare') { Assert-CaseFailure sync $victim }
        Assert-CaseFailure scan $victim
        Assert-Condition ((Get-ArchiveSnapshot) -ceq $before) 'Changed history after case flag changed'
        if ($phase -eq 'delete-source') {
            Assert-Condition ([IO.File]::ReadAllText("$right/sub/A.txt") -ceq 'original') 'Applied stale deletion'
        } else {
            Assert-Condition ([IO.Directory]::GetFileSystemEntries($victim).Length -eq 0) 'Wrote to incompatible folder'
        }
        Set-DirectoryCase $victim enable
        Sync-Change left_to_right
    }
}

function Open-LinkPair([string[]] $Options, [switch] $Peer) {
    $target = $right
    if ($Peer) {
        $shim = (Resolve-Path -LiteralPath "$PSScriptRoot/../_build/default/test/resilience_tests.exe").Path
        $target = "ssh://production/$right"
        $Options += "sshcmd = $shim"
    }
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $target; prefs = @('log = false') + $Options}
}

function Assert-Link([string] $Path, [string] $Target, [bool] $Directory) {
    $entry = Get-Item -Force -LiteralPath $Path
    Assert-Condition ($entry.LinkType -eq 'SymbolicLink' -and $entry.LinkTarget -ceq $Target -and
        $entry.PSIsContainer -eq $Directory) "Wrong link at $Path - $($entry.Attributes) -> $($entry.LinkTarget)"
}

foreach ($mode in 'default', 'true', 'false', 'peer') {
    Test-ReplicaPair "symlink-$mode" -Symlinks {
        if ($mode -eq 'peer') { Open-LinkPair @('links = true') -Peer }
        elseif ($mode -ne 'default') { Open-LinkPair @("links = $mode") }
        [void][IO.Directory]::CreateDirectory("$base/outside")
        [IO.File]::WriteAllText("$base/outside/marker", 'safe')
        [void][IO.File]::CreateSymbolicLink("$left/file", '..\outside\marker')
        [void][IO.Directory]::CreateSymbolicLink("$left/folder", '..\outside')
        [void][IO.Directory]::CreateSymbolicLink("$left/dangling", 'missing')
        $scan = Invoke-Engine scan
        if ($mode -eq 'false') {
            Assert-Condition ($scan.items.Count -eq 0) 'Disabled links offered for sync'
            [IO.File]::WriteAllText("$left/ordinary", 'regular')
            Sync-Change left_to_right
            Assert-Condition ([IO.Directory]::GetFileSystemEntries($right).Length -eq 1) 'Copied an ignored link'
        } else {
            Assert-Condition ($scan.items.Count -eq 3 -and (Invoke-Engine sync).transferred -eq 3) 'Link copy failed'
            Assert-Clean
            Assert-Link "$right/file" '..\outside\marker' $false
            Assert-Link "$right/folder" '..\outside' $true
            Assert-Link "$right/dangling" 'missing' $true
            if ($mode -eq 'true') {
                Open-LinkPair @('links = true')
                Assert-Clean
            }
            # Change only the Windows link kind, preserving the dangling text.
            [IO.Directory]::Delete("$right/dangling")
            [void][IO.File]::CreateSymbolicLink("$right/dangling", 'missing')
            Sync-Change right_to_left
            Assert-Link "$left/dangling" 'missing' $false
            [IO.Directory]::Delete("$left/folder")
            Sync-Change left_to_right
            Assert-Condition (-not [IO.Directory]::Exists("$right/folder")) 'Directory link survived deletion'
        }
        Assert-Condition ([IO.File]::ReadAllText("$base/outside/marker") -ceq 'safe') 'Changed a link target'
    }
}

Test-ReplicaPair 'symlink-follow' -Symlinks {
    Open-LinkPair @('follow = Name item', 'follow = Name folder')
    [void][IO.File]::CreateSymbolicLink("$left/item", '..\target')
    Assert-NameProblem (Invoke-Engine scan) @('item', 'target is missing')
    [IO.File]::WriteAllText("$base/target", 'original')
    Sync-Change left_to_right
    Assert-Condition (-not (Get-Item "$right/item").LinkType -and
        [IO.File]::ReadAllText("$right/item") -ceq 'original') 'Did not follow file link'
    [IO.File]::WriteAllText("$right/item", 'reverse edit')
    Sync-Change right_to_left
    Assert-Link "$left/item" '..\target' $false
    Assert-Condition ([IO.File]::ReadAllText("$base/target") -ceq 'reverse edit') 'Missed target edit'
    [void][IO.Directory]::CreateDirectory("$base/outside")
    [IO.File]::WriteAllText("$base/outside/marker", 'directory contents')
    [void][IO.Directory]::CreateSymbolicLink("$left/folder", '..\outside')
    Sync-Change left_to_right
    Assert-Condition (-not (Get-Item "$right/folder").LinkType -and
        [IO.File]::ReadAllText("$right/folder/marker") -ceq 'directory contents') 'Did not follow directory link'
}

foreach ($action in 'copy', 'delete', 'retarget', 'source', 'parent', 'peer-delete', 'peer-tree', 'default-source', 'chain') {
    Test-ReplicaPair "symlink-swap-$action" -Symlinks {
        if ($action -ne 'default-source') {
            Open-LinkPair @('follow = Name item', 'follow = Name folder') -Peer:($action -like 'peer-*')
        }
        [void][IO.Directory]::CreateDirectory("$base/outside")
        [IO.File]::WriteAllText("$base/outside/item", 'original')
        if ($action -eq 'peer-tree') {
            [void][IO.Directory]::CreateDirectory("$right/tree/folder")
            [IO.File]::WriteAllText("$right/tree/folder/item", 'original')
            $victim = "$right/tree/folder"
        } else {
            foreach ($root in $left, $right) { [void][IO.Directory]::CreateDirectory("$root/folder") }
            [IO.File]::WriteAllText("$left/folder/item", 'original')
            $victim = "$right/folder/item"
            if ($action -in 'retarget', 'chain') {
                [IO.File]::WriteAllText("$base/reviewed", 'original')
                if ($action -eq 'chain') {
                    [void][IO.File]::CreateSymbolicLink("$base/via", 'reviewed')
                    [void][IO.File]::CreateSymbolicLink($victim, '..\..\via')
                    $victim = "$base/via"
                } else { [void][IO.File]::CreateSymbolicLink($victim, '..\..\reviewed') }
            } else { [IO.File]::WriteAllText($victim, 'original') }
            Assert-Condition ((Invoke-Engine scan).items.Count -eq 0) 'Baseline differs'
            if ($action -like '*delete') { [IO.File]::Delete("$left/folder/item") }
            else { [IO.File]::WriteAllText("$left/folder/item", 'new bytes') }
            if ($action -like '*source') { $victim = "$left/folder/item" }
            if ($action -eq 'parent') { $victim = "$right/folder" }
        }
        $scan = Invoke-Engine scan
        Assert-Condition ($scan.items.Count -eq 1 -and $scan.summary.updates_to_do -eq 1) 'Missing reviewed action'
        $directory = $action -in 'parent', 'peer-tree'
        if ($directory) {
            [IO.Directory]::Move($victim, "$base/saved")
            [void][IO.Directory]::CreateSymbolicLink($victim, "$base\outside")
        } else {
            [IO.File]::Move($victim, "$base/saved")
            [void][IO.File]::CreateSymbolicLink($victim, "$base\outside\item")
        }
        $result = Invoke-Engine sync @{confirm_big_deletes = $true}
        Assert-Condition ($result.transferred -eq 0 -and $result.failed.Count -eq 1 -and
            $result.failed[0].error.Contains($(if ($directory) { 'folder' } else { 'item' }))) "Accepted redirect or unclear error $(ConvertTo-Json $result -Compress -Depth 5)"
        Assert-Condition ([IO.File]::ReadAllText("$base/outside/item") -ceq 'original') 'Touched unintended target'
        if ($directory) {
            [IO.Directory]::Delete($victim)
            [IO.Directory]::Move("$base/saved", $victim)
        } else {
            [IO.File]::Delete($victim)
            [IO.File]::Move("$base/saved", $victim)
        }
        if ($action -eq 'peer-tree') {
            Assert-Condition (-not [IO.Directory]::Exists("$left/tree")) 'Partial tree installed'
            Sync-Change right_to_left
        } else {
            Sync-Change left_to_right
            if ($action -like '*delete') { Assert-Condition (-not [IO.File]::Exists($victim)) 'Deletion retry failed' }
            else { Assert-Condition ([IO.File]::ReadAllText("$right/folder/item") -ceq 'new bytes') 'Copy retry failed' }
        }
    }
}

Test-ReplicaPair 'symlink-deletion-source' -Symlinks {
    foreach ($root in $left, $right) { [IO.File]::WriteAllText("$root/sentinel", 'stay') }
    [IO.File]::WriteAllText("$left/item", 'keep')
    Sync-Change left_to_right
    [IO.File]::Delete("$left/item")
    Assert-Condition ((Invoke-Engine scan).items[0].is_deletion) 'Missing deletion'
    [void][IO.File]::CreateSymbolicLink("$left/item", 'missing')
    $result = Invoke-Engine sync @{confirm_big_deletes = $true}
    Assert-Condition ($result.transferred -eq 0 -and $result.failed[0].error.Contains('item') -and
        [IO.File]::ReadAllText("$right/item") -ceq 'keep') 'Applied stale deletion'
    [IO.File]::Delete("$left/item")
    Sync-Change left_to_right
}

if ($DriveTests -or $LoopbackSmb) { . "$PSScriptRoot/windows_storage.ps1" }

if ($script:executed -eq 0) { throw "No tests matched $Case" }
