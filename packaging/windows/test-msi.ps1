# Installs the MSI from dist, checks the files and that the programs run, installs over it, uninstalls. For clean test machines.
$ErrorActionPreference = 'Stop'
$msi = (Get-Item dist\*.msi).FullName
$dir = "$env:ProgramFiles\All2it"
function Invoke-Msi($mode) {
    $p = Start-Process msiexec -ArgumentList $mode, "`"$msi`"", '/qn', '/norestart', '/l*v', 'msi.log' -Wait -PassThru
    if ($p.ExitCode -ne 0) { Get-Content msi.log -Tail 60; throw "msiexec $mode returned $($p.ExitCode)" }
}
Invoke-Msi '/i'
foreach ($f in 'All2it.exe', 'All2itWorker.exe', 'All2itHelper.exe', 'a2cli.exe', 'Qt6Core.dll', 'platforms\qwindows.dll', 'licenses\LICENSE') { if (!(Test-Path "$dir\$f")) { throw "$f is missing" } }
if (!(Get-ChildItem "$env:ProgramData\Microsoft\Windows\Start Menu" -Recurse -Filter 'All2it.lnk')) { throw 'Start menu entry is missing' }

$demo = New-Item -ItemType Directory "$env:RUNNER_TEMP\demo" -Force
'x' | Set-Content "$demo\quarterly report.txt"
$found = & "$dir\a2cli.exe" --index "$env:RUNNER_TEMP\cli.a2index" --root $demo quarterly
if ("$found" -notlike '*quarterly report.txt*') { throw "a2cli found: $found" }

# The window program: first start waits at the welcome screen, so give it settings that mark that as done.
$data = New-Item -ItemType Directory "$env:RUNNER_TEMP\a2data" -Force
'{"welcomeShown":true}' | Set-Content "$data\settings.json"
$app = Start-Process "$dir\All2it.exe" -ArgumentList '--data-dir', "`"$data`"", '--background' -PassThru
Start-Sleep 8
if ($app.HasExited) { throw "All2it.exe ended by itself with code $($app.ExitCode)" }
Start-Process "$dir\All2it.exe" -ArgumentList '--data-dir', "`"$data`"", '--exit' -Wait
if (!$app.WaitForExit(30000)) { throw 'All2it.exe did not exit when asked' }

Invoke-Msi '/i'   # over itself
Invoke-Msi '/x'
if (Test-Path "$dir\All2it.exe") { throw 'Files are left after uninstalling' }
'MSI: install, run, reinstall and uninstall passed'
