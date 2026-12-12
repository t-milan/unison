#Requires -Version 7.3
# Real Win32 sharing and reparse behavior, using the desktop's production IPC.
param([string] $Engine = "$PSScriptRoot/../_build/default/src/linktext.exe", [string] $Case = '*')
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

function Test-ReplicaPair([string] $Name, [scriptblock] $Body) {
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

if ($script:executed -eq 0) { throw "No tests matched $Case" }
