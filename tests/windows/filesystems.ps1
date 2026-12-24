# filesystems.ps1 <folder with test programs>: integration tests on exFAT and FAT32 in virtual disks, taking a watched drive away
# and bringing it back, and a full disk. Needs administrator rights; touches only the disks it creates.
param([Parameter(Mandatory)][string]$Bin)
$ErrorActionPreference = 'Stop'
$Bin = (Resolve-Path $Bin).Path
$work = New-Item -ItemType Directory (Join-Path ([IO.Path]::GetTempPath()) "a2fs-$PID")
$failed = $false
function Disk([string[]]$lines) { $f = "$work\dp.txt"; $lines | Set-Content $f; $o = diskpart /s $f; if ($LASTEXITCODE) { throw ($o -join "`n") } }
$free = @(90..70 | ForEach-Object { [char]$_ } | Where-Object { !(Test-Path "${_}:\") })
$spec = @(@('exfat', 300, $free[0]), @('fat32', 300, $free[1]), @('ntfs', 60, $free[2]))
try {
    foreach ($s in $spec) { Disk "create vdisk file=$work\$($s[0]).vhdx maximum=$($s[1]) type=expandable", "select vdisk file=$work\$($s[0]).vhdx", 'attach vdisk', 'create partition primary', "format fs=$($s[0]) quick", "assign letter=$($s[2])" }
    foreach ($s in $spec[0..1]) {
        "== $($s[0])"
        $env:TEMP = $env:TMP = (New-Item -ItemType Directory "$($s[2]):\t").FullName
        # FAT has neither hard links, junctions, permissions nor a journal.
        & "$Bin\a2_integration_tests.exe" --gtest_brief=1 --gtest_filter='Scanner.SeesTheSame*:Scanner.VeryLong*:CoordinatorTest.*-*HardLinks*:*NetworkPath*:*DriveDisconnect*'
        if ($LASTEXITCODE) { $failed = $true }
    }
    '== taking a watched exFAT drive away and bringing it back'
    $d = "$($spec[0][2]):"
    'x' | Set-Content "$d\holiday.jpg"
    $p = Start-Process "$Bin\a2cli.exe" -ArgumentList '--index', "$work\i", '--root', $d, '--watch', 'holiday' -RedirectStandardOutput "$work\out.txt" -RedirectStandardError "$work\err.txt" -PassThru
    Start-Sleep 4
    Disk "select vdisk file=$work\exfat.vhdx", 'detach vdisk'
    Start-Sleep 5
    Disk "select vdisk file=$work\exfat.vhdx", 'attach vdisk', 'select partition 1', "assign letter=$($spec[0][2]) noerr"
    Start-Sleep 2; 'y' | Set-Content "$d\holiday two.jpg"; Start-Sleep 8
    $p.Kill(); Get-Content "$work\out.txt", "$work\err.txt"
    if (!(Select-String -Quiet 'holiday two.jpg' "$work\out.txt")) { 'FAILED: the drive was not picked up again'; $failed = $true }

    '== full disk'
    $n = "$($spec[2][2]):"
    New-Item -ItemType Directory "$n\data" | Out-Null; 1..300 | ForEach-Object { 'x' | Set-Content "$n\data\file $_" }
    & "$Bin\a2cli.exe" --index "$n\index" --root "$n\data" --count file
    try { $b = New-Object byte[] 65536; $f = [IO.File]::Create("$n\fill"); while ($true) { $f.Write($b, 0, $b.Length); $f.Flush() } } catch { 'disk is full: ' + $_.Exception.InnerException.Message } finally { try { $f.Dispose() } catch {} }
    Remove-Item "$n\data\file 1"
    & "$Bin\a2cli.exe" --index "$n\index" --root "$n\data" --count file; if ($LASTEXITCODE) { $failed = $true }
    Remove-Item "$n\fill"
    & "$Bin\a2cli.exe" --index "$n\index" --root "$n\data" --count file; if ($LASTEXITCODE) { $failed = $true }
    if (Test-Path "$n\index.damaged") { 'FAILED: the full disk damaged the index'; $failed = $true }
} finally {
    foreach ($s in $spec) { try { Disk "select vdisk file=$work\$($s[0]).vhdx", 'detach vdisk noerr' } catch {} }
    Set-Location $PSScriptRoot; Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
if ($failed) { exit 1 }
'file system tests passed'
exit 0  # otherwise the step ends with the code of the last diskpart, which may fail while cleaning up
