# Build the host-side UI previewer (ASCII only, per repo pre-commit rule).
#
# Compiles the SAME sources the firmware uses:
#   ui_render.cpp          canvas / rects / pixels / dirty rect
#   font_cjk.cpp           real CPFT glyph lookup
#   gui_pages_registry.c   the six base pages
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File 03_tools\ui_preview\build.ps1
#   .\ui_preview\ui_preview.exe

$ErrorActionPreference = 'Stop'
$Here    = $PSScriptRoot
$Repo    = Split-Path -Parent (Split-Path -Parent $Here)
$App     = Join-Path $Repo '02_firmware\S3\components\cpet_app'
$V55     = Join-Path $Repo '02_firmware\bringup\bringup_s3_v55'
$Font    = Join-Path $Repo '02_firmware\S3\assets\font16.cpft'
$Out     = Join-Path $Here 'ui_preview.exe'

$Gxx = (Get-Command g++ -ErrorAction SilentlyContinue).Source
if (-not $Gxx) { Write-Host 'g++ not found in PATH (need MinGW-w64)' -ForegroundColor Red; exit 1 }
Write-Host "using $Gxx"

$inc = @(
    (Join-Path $App 'include'),
    (Join-Path $V55 'main')
)

$args = @('-O2', '-std=c++17', '-w')
foreach ($d in $inc) { $args += @('-I', $d) }
$args += @(
    (Join-Path $Here 'preview_main.c'),
    (Join-Path $App  'src\ui_render.cpp'),
    (Join-Path $App  'src\font_cjk.cpp'),
    '-x', 'c++',
    (Join-Path $V55 'main\gui_pages_registry.c'),
    '-o', $Out
)

Write-Host 'compiling...'
& $Gxx @args
if ($LASTEXITCODE -ne 0) { Write-Host 'build FAILED' -ForegroundColor Red; exit $LASTEXITCODE }
Write-Host "built: $Out" -ForegroundColor Green

# run in an out dir so the ppm files do not pollute the tool dir
$outDir = Join-Path $Here 'out'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
Copy-Item $Font (Join-Path $outDir 'font16.cpft') -Force
Push-Location $outDir
try {
    & $Out 'font16.cpft'
    if ($LASTEXITCODE -ne 0) { Write-Host 'run FAILED' -ForegroundColor Red; exit $LASTEXITCODE }
} finally { Pop-Location }

$py = 'C:\Program Files\Python39\python.exe'
if (Test-Path $py) {
    Write-Host 'converting ppm -> png ...'
    & $py -c @"
from PIL import Image
import glob, os
os.chdir(r'$outDir')
for f in sorted(glob.glob('page*.ppm') + glob.glob('calib*.ppm')):
    Image.open(f).save(f[:-4] + '.png')
    print('  ', f[:-4] + '.png')
"@
}
Write-Host "done. PNGs in $outDir" -ForegroundColor Green
