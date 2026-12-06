# In-game movement autotest (2026-10-15). Uses bin\amphs-autotest.exe = copy of
# the amphs.exe built with `build.bat autotest` (embeds amphs-autotest.dll);
# bin\amphs.exe stays the ship build. The loader asks for admin (UAC), so run
# this elevated, or through the AmphsAutotest task (install_task.ps1).
#   1. closes CS2 if open
#   2. writes %TEMP%\amphs_autotest.go (map, max candidates, bases, quit)
#   3. amphs-autotest.exe --inject-game (saved loader session; launches CS2)
#   4. the DLL loads the map, runs the scenarios, writes amphs_autotest.json, quits
param(
    [string]$Map = 'de_mirage',
    [int]$Max = 8,
    [string[]]$Base = @(),
    [switch]$NoQuit
)
$ErrorActionPreference = 'Continue'
$temp = [IO.Path]::GetTempPath()
$log = Join-Path $temp 'amphs_autotest_runner.log'
function Say($m) { $line = "[{0:HH:mm:ss}] {1}" -f (Get-Date), $m; Add-Content -Path $log -Value $line; Write-Host $line }

Say "runner start (map=$Map max=$Max bases=$($Base.Count))"
$exe = Join-Path $PSScriptRoot '..\..\..\bin\amphs-autotest.exe' | Resolve-Path -ErrorAction SilentlyContinue
if (-not $exe) { Say 'amphs-autotest.exe not found'; exit 2 }

$cs2 = Get-Process cs2 -ErrorAction SilentlyContinue
if ($cs2) {
    Say "closing cs2 pid=$($cs2.Id)"
    $cs2 | Stop-Process -Force -ErrorAction SilentlyContinue
    foreach ($i in 1..30) { if (-not (Get-Process cs2 -ErrorAction SilentlyContinue)) { break }; Start-Sleep 1 }
    if (Get-Process cs2 -ErrorAction SilentlyContinue) { Say 'cs2 did not close'; exit 3 }
    Start-Sleep 3
}

$goPath = Join-Path $temp 'amphs_autotest.go'
$go = @("map $Map", "max $Max")
foreach ($b in $Base) { $go += "base $b" }
if (-not $NoQuit) { $go += 'quit' }
Set-Content -Path $goPath -Value $go -Encoding ascii
Remove-Item (Join-Path $temp 'amphs_autotest.json') -ErrorAction SilentlyContinue

Say "inject: $exe --inject-game"
try {
    $p = Start-Process -FilePath $exe -ArgumentList '--inject-game' -PassThru -Wait -ErrorAction Stop
    Say "loader exit=$($p.ExitCode) (0 ok, 8 no saved session, 9 login, 11 timeout, 12 inject failed)"
    exit $p.ExitCode
} catch {
    # No elevation: never leave the arming file behind.
    Remove-Item $goPath -ErrorAction SilentlyContinue
    Say "loader did not start: $($_.Exception.Message)"
    exit 4
}
