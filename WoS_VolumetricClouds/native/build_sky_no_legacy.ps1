$ErrorActionPreference = 'Stop'
$fxc = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x86\fxc.exe'
$nativeDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$gameRoot = Split-Path -Parent (Split-Path -Parent $nativeDir)
$outDir = Join-Path $gameRoot 'exWoS\Sky_NoLegacy\GAME'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

# Only the sky pass is replaced. It keeps the live-menu cloud constants, so the
# F3 menu and the camera basis the hook reads from this shader keep working; the
# mod sits above Clouds_LiveMenu in exWoS.config.ini and wins the same file.
& $fxc /nologo /T ps_3_0 /E main /O3 /D CLOUD_LIVE_MENU=1 `
    /Fo (Join-Path $outDir '0x943648A9.rvb_skybox.pcps') `
    (Join-Path $nativeDir 'rvb_skybox_gradient.hlsl')
if ($LASTEXITCODE -ne 0) { throw 'gradient sky pass failed to compile' }

$manifest = @'
{
    "name": "Sky - No Legacy Panorama",
    "version": "1.0.0",
    "author": "Claude",
    "description": "Engine horizon/zenith/fog gradient instead of the painted sky panorama; live-menu clouds kept."
}
'@
Set-Content -Path (Join-Path (Split-Path -Parent $outDir) 'mod.json') -Value $manifest -Encoding utf8

Write-Host "Gradient sky pass built in $outDir"
