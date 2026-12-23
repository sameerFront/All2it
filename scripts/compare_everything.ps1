# Compares All2it with Everything 1.4 on the same generated file list. Everything runs as a separate instance with its own
# temporary settings and database; an existing Everything and its settings are not touched. Needs no administrator rights.
#   powershell -File scripts\compare_everything.ps1 [-Count 1000000]
param([int]$Count = 1000000, [string]$Everything = "$env:ProgramFiles\Everything\Everything.exe", [string]$Bench = "$PSScriptRoot\..\build\release\bin\a2bench.exe")
$ErrorActionPreference = 'Stop'
$dir = Join-Path ([IO.Path]::GetTempPath()) "a2cmp-$PID"
New-Item -ItemType Directory $dir | Out-Null
$list = "$dir\list.efu"
& $Bench export $Count $list
@"
[Everything]
run_as_admin=0
auto_include_fixed_volumes=0
auto_include_removable_volumes=0
auto_include_fixed_refs_volumes=0
auto_include_removable_refs_volumes=0
check_for_updates_on_startup=0
filelists="$($list.Replace('\','\\'))"
filelist_monitor_changes="0"
"@ | Out-File -Encoding ascii "$dir\Everything.ini"
$p = Start-Process $Everything -ArgumentList '-instance', 'a2cmp', '-config', "`"$dir\Everything.ini`"", '-db', "`"$dir\Everything.db`"", '-startup' -PassThru
try { Start-Sleep 3; & $Bench everything $Count } finally {
    Start-Process $Everything -ArgumentList '-instance', 'a2cmp', '-exit' -Wait
    if (!$p.WaitForExit(15000)) { $p.Kill() }
    Remove-Item -Recurse -Force $dir
}
