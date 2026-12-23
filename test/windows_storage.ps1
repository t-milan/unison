# Sourced by windows_filesystem_tests.ps1 only when explicitly selected.
# Expose a private fixture under a spare letter in this logon session.
# Never disconnect a network session or remove another mapping.
if (-not ('FixtureDrive' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

public static class FixtureDrive {
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern bool DefineDosDevice(uint flags, string name, string target);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern uint QueryDosDevice(string name, StringBuilder path, int length);

    public static bool Free(string name) {
        var buffer = new StringBuilder(1024);
        return QueryDosDevice(name, buffer, buffer.Capacity) == 0 &&
               Marshal.GetLastWin32Error() == 2; // ERROR_FILE_NOT_FOUND
    }

    public static void Map(string name, string target, bool remove) {
        const uint Raw = 1, Remove = 2, Exact = 4, NoBroadcast = 8;
        if (!remove && !Free(name)) throw new InvalidOperationException("Occupied drive " + name);
        if (!DefineDosDevice(Raw | NoBroadcast | (remove ? Remove | Exact : 0), name, target))
            throw new Win32Exception(Marshal.GetLastWin32Error());
    }

    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern SafeFileHandle CreateFile(string path, uint access, uint share,
        IntPtr security, uint disposition, uint flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError=true)]
    static extern bool GetFileInformationByHandle(SafeFileHandle handle, out Info data);
    [StructLayout(LayoutKind.Sequential)]
    struct Info {
        public uint attrs, createdLow, createdHigh, accessLow, accessHigh, writeLow, writeHigh;
        public uint volume, sizeHigh, sizeLow, links, indexHigh, indexLow;
    }

    public static string Id(string path) {
        using (var h = CreateFile(path, 0x80, 7, IntPtr.Zero, 3, 0x02200000, IntPtr.Zero)) {
            Info info;
            if (h.IsInvalid || !GetFileInformationByHandle(h, out info))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot read directory ID " + path);
            return String.Format("{0:x8}-{1:x8}{2:x8}", info.volume, info.indexHigh, info.indexLow);
        }
    }
}
'@
}

function Get-FixtureLetter {
    foreach ($code in 90..71) {
        $name = [string][char]$code
        $drive = $name + ':'
        if ([FixtureDrive]::Free($drive) -and -not (Test-Path "HKCU:\Network\$name") -and
            -not (Get-PSDrive -Name $name -ErrorAction SilentlyContinue)) { return $drive }
    }
    throw 'No unused drive letter available'
}

function Invoke-WithDrive([string] $Backing, [scriptblock] $Body, [switch] $MissingShare) {
    Assert-Condition ($Backing -in $right, $other) 'Unexpected backing directory'
    $target = if ($MissingShare) {
        # Exercise the redirector's real ERROR_BAD_NET_NAME without
        # closing an existing network connection or changing a share.
        '\??\UNC\localhost\velo-test-' + [guid]::NewGuid().ToString('N') + '\fixture'
    } elseif ($kind -eq 'smb') {
        '\??\UNC\localhost\' + $Backing.Replace(':','$')
    } else { '\??\' + $Backing }
    [FixtureDrive]::Map($letter, $target, $false)
    try { & $Body } finally { [FixtureDrive]::Map($letter, $target, $true) }
}

function Open-StoragePair([string] $Target) {
    $null = Invoke-Engine open_profile @{root1 = $left; root2 = $Target; prefs = @('log = false')}
}

$kinds = @()
if ($DriveTests) { $kinds += 'local' }
if ($LoopbackSmb) { $kinds += 'smb' }
foreach ($kind in $kinds) {
    $scenarios = @('offline-copy', 'offline-delete', 'wrong-copy', 'wrong-delete', 'reconnect')
    if ($kind -eq 'smb') { $scenarios += 'lost-share' }
    foreach ($scenario in $scenarios) {
        Test-ReplicaPair "storage-$kind-$scenario" {
            Assert-Condition ($base -match '^[A-Za-z]:\\') 'Expected a drive-local temporary directory'
            $letter = Get-FixtureLetter
            $mapped = "$letter\replica"
            $original = Join-Path $right replica
            $other = Join-Path $base other
            $replacement = Join-Path $other replica
            foreach ($dir in $left, $original, $replacement) {
                [void][IO.Directory]::CreateDirectory($dir)
                [IO.File]::WriteAllText("$dir/keep", 'sentinel')
                [IO.File]::WriteAllText("$dir/item", 'original')
            }
            $delete = $scenario -like '*delete'
            $baseline = Invoke-WithDrive $right {
                $id = [FixtureDrive]::Id($mapped)
                Open-StoragePair $mapped
                Assert-Condition ((Invoke-Engine scan).items.Count -eq 0) 'Initial trees differ'
                if ($delete) { [IO.File]::Delete("$left/item") }
                else { [IO.File]::WriteAllText("$left/item", 'new contents') }
                $plan = Invoke-Engine scan
                Assert-Condition ($plan.items.Count -eq 1 -and $plan.items[0].direction -eq 'left_to_right' -and
                    [bool] $plan.items[0].is_deletion -eq $delete) 'Unexpected storage plan'
                @{id = $id; archives = Get-ArchiveSnapshot}
            }
            Assert-Condition ([FixtureDrive]::Free($letter)) 'Mapping still active'
            if ($scenario -like 'offline-*') {
                Assert-RootFailure sync $mapped
                Assert-RootFailure scan $mapped
            } elseif ($scenario -eq 'lost-share') {
                Invoke-WithDrive $right {
                    Assert-RootFailure sync $mapped 'cannot be verified'
                    Assert-RootFailure scan $mapped 'cannot be verified'
                } -MissingShare
            } elseif ($scenario -like 'wrong-*') {
                Invoke-WithDrive $other {
                    Assert-Condition ([FixtureDrive]::Id($mapped) -cne $baseline.id) 'Replacement ID is identical'
                    Assert-RootFailure sync $mapped 'replaced'
                    Open-StoragePair $mapped
                    Assert-RootFailure scan $mapped 'replaced'
                }
            }
            Assert-Condition ([IO.File]::ReadAllText("$left/keep") -ceq 'sentinel' -and
                $(if ($delete) { -not [IO.File]::Exists("$left/item") }
                  else { [IO.File]::ReadAllText("$left/item") -ceq 'new contents' })) 'Changed surviving source'
            Assert-Condition ((Get-ArchiveSnapshot) -ceq $baseline.archives) 'Changed committed history'
            foreach ($dir in $original, $replacement) {
                Assert-Condition ([IO.File]::ReadAllText("$dir/item") -ceq 'original' -and
                    [IO.File]::ReadAllText("$dir/keep") -ceq 'sentinel' -and
                    [IO.Directory]::GetFileSystemEntries($dir).Length -eq 2) 'Modified a disconnected or wrong replica'
            }
            Invoke-WithDrive $right {
                $id = [FixtureDrive]::Id($mapped)
                Write-Verbose "$kind $scenario ID before $($baseline.id) after $id" -Verbose
                Assert-Condition ($id -ceq $baseline.id) 'Directory ID changed on reconnect'
                if ($scenario -eq 'reconnect') {
                    Assert-Condition ((Invoke-Engine sync).transferred -eq 1) 'Unchanged drive rejected'
                } else { Sync-Change left_to_right }
                Open-StoragePair $mapped
                Assert-Clean
                Assert-Condition ([IO.File]::ReadAllText("$original/keep") -ceq 'sentinel' -and
                    [IO.File]::ReadAllText("$replacement/item") -ceq 'original') 'Unexpected mutation after retry'
                if ($delete) { Assert-Condition (-not [IO.File]::Exists("$original/item")) 'Deletion retry failed' }
                else { Assert-Condition ([IO.File]::ReadAllText("$original/item") -ceq 'new contents') 'Copy retry failed' }
            }
        }
    }
}

if ($LoopbackSmb) {
    Test-ReplicaPair 'storage-smb-staging-names' {
        Open-StoragePair ('\\localhost\' + $right.Replace(':','$'))
        foreach ($dir in $left, $right) {
            [IO.File]::WriteAllText("$dir/.unison.tracked.unison.dat", 'tracked')
        }
        $null = Invoke-Engine scan
        $hashes = @(Get-ChildItem -LiteralPath $state -File -Filter 'ar*' |
            ForEach-Object { $_.Name.Substring(2) })
        Assert-Condition ($hashes.Count -eq 2) 'Expected two archives'
        $files = @('.unison.tracked.unison.dat', '.UNISON.upper.UNISON.DAT',
                   '.unison.foreign.ffffffffffffffffffffffffffffffff.unison.dat')
        foreach ($hash in $hashes) { $files += ".unison.item.$hash.unison.dat" }
        foreach ($file in $files) {
            [IO.File]::WriteAllText("$right/$file", "user data $file")
            [IO.File]::SetLastWriteTimeUtc("$right/$file", [datetime]::UtcNow.AddDays(-40))
        }
        $folder = ".unison.folder.$($hashes[0]).unison.dat"
        [void][IO.Directory]::CreateDirectory("$right/$folder")
        [IO.File]::WriteAllText("$right/$folder/payload.dat", 'also user data')
        [IO.File]::WriteAllText("$left/item", 'incoming')
        $scan = Invoke-Engine scan
        Assert-Condition ($scan.items.Count -eq ($files.Count + 2)) 'Hidden user data in Compare'
        $sync = Invoke-Engine sync
        Assert-Condition ($sync.exit_code -eq 0 -and $sync.transferred -eq $scan.items.Count) 'Name collision'
        foreach ($dir in $left, $right) {
            foreach ($file in $files) {
                Assert-Condition ([IO.File]::ReadAllText("$dir/$file") -ceq "user data $file") "Changed $file"
            }
            Assert-Condition ([IO.File]::ReadAllText("$dir/$folder/payload.dat") -ceq 'also user data' -and
                [IO.File]::ReadAllText("$dir/item") -ceq 'incoming') 'Lost file or folder'
        }
        Assert-Clean
    }

    Test-ReplicaPair 'storage-smb-staging-expiry' {
        Open-StoragePair ('\\localhost\' + $right.Replace(':','$'))
        $null = Invoke-Engine scan
        $archives = @(Get-ChildItem -LiteralPath $state -File -Filter 'ar*')
        Assert-Condition ($archives.Count -eq 2) 'Missing archive hashes'
        $old = foreach ($archive in $archives) {
            $dir = "$right/.unison.stale.$($archive.Name.Substring(2)).unison.tmp"
            [void][IO.Directory]::CreateDirectory($dir)
            [IO.File]::WriteAllText("$dir/payload.dat", 'stale')
            [IO.Directory]::SetLastWriteTimeUtc($dir, [datetime]::UtcNow.AddDays(-40))
            $dir
        }
        $foreign = "$right/.unison.stale.ffffffffffffffffffffffffffffffff.unison.tmp"
        [IO.File]::WriteAllText($foreign, 'unrelated')
        [IO.File]::SetLastWriteTimeUtc($foreign, [datetime]::UtcNow.AddDays(-40))
        Assert-Clean
        $remaining = @($old | Where-Object { [IO.Directory]::Exists($_) })
        Assert-Condition ($remaining.Count -eq 1 -and
            [IO.File]::ReadAllText("$($remaining[0])/payload.dat") -ceq 'stale' -and
            [IO.File]::ReadAllText($foreign) -ceq 'unrelated') 'Incorrect archive-specific staging cleanup'
    }

    Test-ReplicaPair 'storage-smb-staging-long' {
        Open-StoragePair ('\\localhost\' + $right.Replace(':','$'))
        $name = ('x' * 190) + '.txt'
        [IO.File]::WriteAllText("$left/$name", 'read-only')
        [IO.File]::SetAttributes("$left/$name", 'ReadOnly')
        Sync-Change left_to_right
        Assert-Condition ((Get-Item -LiteralPath "$right/$name").IsReadOnly -and
            [IO.File]::ReadAllText("$right/$name") -ceq 'read-only' -and
            [IO.Directory]::GetFileSystemEntries($right).Length -eq 1) 'Incorrect long file installation'
    }

    Test-ReplicaPair 'storage-smb-staging-retry' {
        Open-StoragePair ('\\localhost\' + $right.Replace(':','$'))
        foreach ($dir in $left, $right) { [IO.File]::WriteAllText("$dir/item", 'original') }
        $null = Invoke-Engine scan
        [IO.File]::WriteAllText("$left/item", 'pending edit')
        $null = Invoke-Engine scan
        $handle = [IO.File]::Open("$right/item", 'Open', 'Read', 'Read')
        try {
            $sync = Invoke-Engine sync
            Assert-Condition ($sync.failed.Count -eq 1 -and $sync.transferred -eq 0 -and
                [IO.File]::ReadAllText("$right/item") -ceq 'original') 'Locked replacement lost data'
        } finally { $handle.Dispose() }
        $stages = @(Get-ChildItem -LiteralPath $right -Force -Directory -Filter '.unison.*.unison.tmp')
        Assert-Condition ($stages.Count -eq 1 -and
            [IO.File]::ReadAllText("$($stages[0].FullName)/payload.dat") -ceq 'pending edit') 'Missing staged payload'
        Sync-Change left_to_right
        Assert-Condition ([IO.File]::ReadAllText("$right/item") -ceq 'pending edit' -and
            [IO.Directory]::GetFileSystemEntries($right).Length -eq 1) 'Wrong retry contents or leftover stage'

        # Simulate an interrupted copy made by the old engine at this exact path.
        [IO.File]::WriteAllText($stages[0].FullName, 'partial')
        [IO.File]::WriteAllText("$left/item", 'another edit for retry')
        Sync-Change left_to_right
        Assert-Condition ([IO.File]::ReadAllText("$right/item") -ceq 'another edit for retry' -and
            [IO.Directory]::GetFileSystemEntries($right).Length -eq 1) 'Legacy staging retry failed'
    }

    Test-ReplicaPair 'storage-smb-unc' {
        Assert-Condition ($right -match '^[A-Za-z]:\\') 'Expected a drive-local temporary directory'
        $unc = '\\localhost\' + $right.Replace(':','$')
        Open-StoragePair $unc
        [IO.File]::WriteAllText("$left/item", 'local edit')
        Sync-Change left_to_right
        Assert-Condition ([IO.File]::ReadAllText("$right/item") -ceq 'local edit') 'UNC transfer failed'
        [IO.File]::WriteAllText("$right/item", 'reverse edit')
        Sync-Change right_to_left
        Assert-Condition ([IO.File]::ReadAllText("$left/item") -ceq 'reverse edit') 'UNC read failed'
        Open-StoragePair $unc
        Assert-Clean
    }
}
