# Build and run the Shell-layer (overlay) host renderer (ASCII only).
#
# WHY THIS EXISTS
# ---------------
# The overlay (TOAST / BUSY / SLIDER / KBD / INFO) lives in main/gui_shell_glue.c,
# which includes esp_log / esp_timer / ui_display_bridge / touch_bridge. Those pull
# in ESP-IDF, so that file cannot be host-compiled as-is -- which used to mean
# "the overlay can only be checked by eye on the board".
#
# This folder stubs exactly the 4 device headers that file needs, then compiles the
# REAL main/gui_shell_glue.c together with the REAL page registry and the REAL
# ui_render, so every overlay is exercised through the production code path
# (dispatch_intent -> ui_nav_dispatch -> overlay draw) and dumped as pixels.
#
# It already paid for itself: the first render showed TOAST sitting on top of the
# slider bar, and panels invisible against same-coloured cards. Both are fixed.
#
# Output: 03_tools/ui_preview/out/w0..w6 (*.ppm, plus *.png when Pillow exists).

$ErrorActionPreference = 'Stop'
$Here = $PSScriptRoot
$Repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $Here))
$V55  = Join-Path $Repo '02_firmware\bringup\bringup_s3_v55'
$App  = Join-Path $V55 'components\cpet_app'
$OutDir = Join-Path (Split-Path -Parent $Here) 'out'
$Exe  = Join-Path $Here 'wire_host.exe'

$Gxx = (Get-Command g++ -ErrorAction SilentlyContinue).Source
if (-not $Gxx) { Write-Host 'g++ not found in PATH (need MinGW-w64)' -ForegroundColor Red; exit 1 }

Write-Host 'compiling wire_host...'
& $Gxx -O1 -std=c++17 -w `
    -I (Join-Path $Here 'stubs') -I (Join-Path $V55 'main') -I (Join-Path $App 'include') `
    (Join-Path $Here 'main.cpp') `
    (Join-Path $Here 'stubs_impl.cpp') `
    -x c++ `
    (Join-Path $V55 'main\gui_shell_glue.c') `
    (Join-Path $V55 'main\ui_calib_page.c') `
    (Join-Path $V55 'main\ui_nav.c') `
    (Join-Path $V55 'main\gui_pages_registry.c') `
    (Join-Path $App 'src\ui_render.cpp') `
    (Join-Path $App 'src\font_cjk.cpp') `
    -o $Exe
if ($LASTEXITCODE -ne 0) { Write-Host 'build FAILED' -ForegroundColor Red; exit $LASTEXITCODE }

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Push-Location $OutDir
try {
    & $Exe
    if ($LASTEXITCODE -ne 0) { Write-Host 'run FAILED' -ForegroundColor Red; exit $LASTEXITCODE }
} finally { Pop-Location }

$py = 'C:\Program Files\Python39\python.exe'
if (Test-Path $py) {
    & $py -c @"
from PIL import Image
import glob, os
os.chdir(r'$OutDir')
for f in sorted(glob.glob('w*.ppm')):
    Image.open(f).save(f[:-4] + '.png')
    print('  ', f[:-4] + '.png')
"@
}
Write-Host "done. PPM/PNG in $OutDir" -ForegroundColor Green
