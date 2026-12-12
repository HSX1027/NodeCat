# Build and run the input-mapping host assertions (ASCII only).
#
# WIRE (2026-12-04): compiles the SAME translation layer the firmware uses
# (main/ui_nav.c: ui_nav_intent_from_touch / ui_nav_intent_from_key, which also
# owns the dead-zone rule via main/ui_panel_geom.h) against a small driver.
#
# Kept separate from build_nav_test.ps1 on purpose: that one asserts the STATE
# MACHINE (dispatch / overlays / stack), this one asserts the TRANSLATION layer
# (gesture -> intent -> action). Different owners can extend them independently.

$ErrorActionPreference = 'Stop'
$Here = $PSScriptRoot
$Repo = Split-Path -Parent (Split-Path -Parent $Here)
$V55  = Join-Path $Repo '02_firmware\bringup\bringup_s3_v55'
$Out  = Join-Path $Here 'nav_intent_test.exe'

$Gxx = (Get-Command g++ -ErrorAction SilentlyContinue).Source
if (-not $Gxx) { Write-Host 'g++ not found in PATH' -ForegroundColor Red; exit 1 }

Write-Host 'compiling nav_intent_test...'
& $Gxx -O1 -std=c++17 -w `
    -I (Join-Path $V55 'main') `
    -I (Join-Path $V55 'components\cpet_app\include') `
    (Join-Path $Here 'nav_intent_test.c') `
    (Join-Path $V55 'main\ui_nav.c') `
    -o $Out
if ($LASTEXITCODE -ne 0) { Write-Host 'build FAILED' -ForegroundColor Red; exit $LASTEXITCODE }

& $Out
exit $LASTEXITCODE
