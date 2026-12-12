# Build and run the ui_nav host assertions (ASCII only).
#
# Compiles the SAME state machine the firmware uses (main/ui_nav.c) against a
# tiny test driver, so interaction logic can be verified without a board.

$ErrorActionPreference = 'Stop'
$Here = $PSScriptRoot
$Repo = Split-Path -Parent (Split-Path -Parent $Here)
$V55  = Join-Path $Repo '02_firmware\bringup\bringup_s3_v55'
$Out  = Join-Path $Here 'nav_test.exe'

$Gxx = (Get-Command g++ -ErrorAction SilentlyContinue).Source
if (-not $Gxx) { Write-Host 'g++ not found in PATH' -ForegroundColor Red; exit 1 }

Write-Host 'compiling nav_test...'
& $Gxx -O1 -std=c++17 -w -I (Join-Path $V55 'main') `
    (Join-Path $Here 'nav_test.c') `
    (Join-Path $V55 'main\ui_nav.c') `
    -o $Out
if ($LASTEXITCODE -ne 0) { Write-Host 'build FAILED' -ForegroundColor Red; exit $LASTEXITCODE }

& $Out
exit $LASTEXITCODE
