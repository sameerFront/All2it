# Starts All2it in the background with its own data folder and reports start-up, memory, CPU and disk use.
#   powershell -File scripts\measure_app.ps1 [-Exe path] [-Data folder] [-Seconds 60]
param([string]$Exe = "$PSScriptRoot\..\build\release\bin\All2it.exe", [string]$Data = "$PSScriptRoot\..\build\run", [int]$Seconds = 60)
$Exe = (Resolve-Path $Exe).Path
New-Item -ItemType Directory -Force $Data | Out-Null
$Data = (Resolve-Path $Data).Path
if (-not (Test-Path "$Data\settings.json")) { '{"welcomeShown":true,"hotkeyEnabled":false}' | Out-File -Encoding ascii "$Data\settings.json" }
Remove-Item "$Data\all2it.log" -ErrorAction SilentlyContinue
$p = Start-Process $Exe -ArgumentList '--background', '--data-dir', "`"$Data`"" -PassThru
$clock = [Diagnostics.Stopwatch]::StartNew()
do { Start-Sleep -Milliseconds 100; $log = Get-Content "$Data\all2it.log" -ErrorAction SilentlyContinue } until (($log -match 'index.loaded') -or $clock.Elapsed.TotalSeconds -gt 60)
$first = ($log -match 'index.loaded') -match 'result=0'
if (-not $first) { do { Start-Sleep -Milliseconds 250; $log = Get-Content "$Data\all2it.log" } until ((($log -match 'scan.done').Count -ge 2) -or $clock.Elapsed.TotalSeconds -gt 300) }
"ready after {0:N1} s ({1})" -f $clock.Elapsed.TotalSeconds, $(if ($first) { 'saved index' } else { 'first scan' })
Start-Sleep 15
function Sample { $q = Get-CimInstance Win32_Process -Filter "ProcessId=$($p.Id)"; $g = Get-Process -Id $p.Id; [pscustomobject]@{ Cpu = $g.TotalProcessorTime.TotalSeconds; Private = $g.PrivateMemorySize64; Working = $g.WorkingSet64; Read = $q.ReadTransferCount; Write = $q.WriteTransferCount; Handles = $g.HandleCount; Threads = $g.Threads.Count } }
$a = Sample; Start-Sleep $Seconds; $b = Sample
"idle for $Seconds s: CPU {0:N2} % of one core, read {1:N1} MB, written {2:N1} MB" -f (($b.Cpu - $a.Cpu) / $Seconds * 100), (($b.Read - $a.Read) / 1MB), (($b.Write - $a.Write) / 1MB)
"memory: private {0:N0} MB, working set {1:N0} MB, {2} handles, {3} threads" -f ($b.Private / 1MB), ($b.Working / 1MB), $b.Handles, $b.Threads
$stop = [Diagnostics.Stopwatch]::StartNew()
& $Exe --exit --data-dir "$Data" | Out-Null
if ($p.WaitForExit(30000)) { "closed in {0:N1} s, exit code {1}" -f $stop.Elapsed.TotalSeconds, $p.ExitCode } else { "did not close within 30 s" }
Get-ChildItem $Data | ForEach-Object { "{0,-22} {1,10:N1} KB" -f $_.Name, ($_.Length / 1KB) }
Get-Content "$Data\all2it.log"
