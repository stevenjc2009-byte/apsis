# APSIS — launch apsis.3dsx in an isolated Azahar instance, capture, and shut down.
#
# Runs a RENAMED COPY of Azahar (azahar_apsis.exe). This is not cosmetic: the parallel
# Model Kit / Blocksmith sessions on this machine run `taskkill /F /IM azahar.exe`,
# which kills every instance by name. Blocksmith lost ~40 minutes to runs dying at
# random row counts before this was diagnosed. A differently-named binary is immune,
# and still shares the same virtual SD card.
#
# We kill ONLY our own PID. Never `taskkill /IM`.
#
# Usage:
#   powershell -NoProfile -File tools/run_azahar.ps1 -Seconds 8 -Shots "2,6"

param(
    [string]$Emu     = "",
    [string]$Rom     = "",
    [int]   $Seconds = 8,
    [string]$Shots   = "3",
    [string]$OutDir  = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)

if (-not $Emu)    { $Emu    = Join-Path $env:APSIS_EMU "azahar_apsis.exe" }
if (-not $Rom)    { $Rom    = Join-Path $root "apsis.3dsx" }
if (-not $OutDir) { $OutDir = Join-Path $env:TEMP "apsis-shots" }

if (-not (Test-Path $Emu)) { Write-Error "emulator not found: $Emu"; exit 2 }
if (-not (Test-Path $Rom)) { Write-Error "rom not found: $Rom"; exit 3 }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$shotTimes = $Shots.Split(",") | ForEach-Object { [int]$_.Trim() } | Sort-Object

$proc = Start-Process -FilePath $Emu -ArgumentList "`"$Rom`"" -PassThru
Write-Output "launched pid=$($proc.Id) rom=$Rom"

$elapsed = 0
foreach ($t in $shotTimes) {
    Start-Sleep -Seconds ($t - $elapsed)
    $elapsed = $t
    if ($proc.HasExited) { Write-Output "EXITED EARLY at ${t}s code=$($proc.ExitCode)"; break }
    $proc.Refresh()
    $out = Join-Path $OutDir ("t{0:d3}.png" -f $t)
    & powershell -NoProfile -File (Join-Path $root "tools\capture.ps1") -ProcId $proc.Id -Out $out
}

if (-not $proc.HasExited) {
    Start-Sleep -Seconds ([Math]::Max(0, $Seconds - $elapsed))
}

if ($proc.HasExited) {
    Write-Output "process exited on its own, code=$($proc.ExitCode)"
} else {
    Stop-Process -Id $proc.Id -Force        # our PID only, never -Name
    Write-Output "stopped pid=$($proc.Id)"
}
Write-Output "shots in $OutDir"
