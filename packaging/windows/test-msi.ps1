# Installs the MSI from dist, checks the files and that the programs run, installs over it, uninstalls. For clean test machines.
$ErrorActionPreference = 'Stop'
$msi = (Get-Item dist\*.msi).FullName
$dir = "$env:ProgramFiles\All2it"
function Invoke-Msi($mode, $file = $msi) {
    $p = Start-Process msiexec -ArgumentList $mode, "`"$file`"", '/qn', '/norestart', '/l*v', 'msi.log' -Wait -PassThru
    if ($p.ExitCode -ne 0) { Get-Content msi.log -Tail 60; throw "msiexec $mode returned $($p.ExitCode)" }
}
# Over the release before, as people do: every file has to be there afterwards, and the programs have to be the new ones.
$null = (Get-Item $msi).Name -match '^All2it-v(?<v>.+)-windows-(?<a>.+)\.msi$'
$version = $Matches.v; $arch = $Matches.a
$before = "$env:RUNNER_TEMP\before.msi"
Invoke-WebRequest "https://github.com/sameerFront/All2it/releases/download/v0.1.0-beta.2/All2it-v0.1.0-beta.2-windows-$arch.msi" -OutFile $before
Invoke-Msi '/i' $before
$old = (Get-Item "$dir\All2it.exe").VersionInfo.ProductVersion
$files = Get-ChildItem $dir -Recurse -File | ForEach-Object FullName
Invoke-Msi '/i'
foreach ($f in $files) { if (!(Test-Path $f)) { throw "$f is missing after the upgrade" } }
foreach ($f in 'All2it.exe', 'All2itWorker.exe', 'All2itHelper.exe', 'a2cli.exe') {
    $v = (Get-Item "$dir\$f").VersionInfo.ProductVersion
    if ($v -ne $version) { throw "$f is $v after the upgrade, expected $version" }
}
$entries = @(Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*' | Where-Object DisplayName -like 'All2it*')
if ($entries.Count -ne 1) { throw "$($entries.Count) entries in the list of installed programs" }
"upgraded $old to $version"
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
'MSI: upgrade, run, reinstall and uninstall passed'
