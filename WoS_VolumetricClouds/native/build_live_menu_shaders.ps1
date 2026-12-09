$ErrorActionPreference = 'Stop'
$fxc = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x86\fxc.exe'
$nativeDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$gameRoot = Split-Path -Parent (Split-Path -Parent $nativeDir)
$outDir = Join-Path $gameRoot 'exWoS\Clouds_LiveMenu\GAME'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

# The volumetric clouds live in the depth of field pass: it is the only replaced
# shader that receives the depth buffer, and therefore the only place where the
# volume can be clipped by the city geometry. The flat skybox layer is a separate
# mod file and is left untouched here.
& $fxc /nologo /T ps_3_0 /E main /O3 /D CLOUD_LIVE_MENU=1 `
    /Fo (Join-Path $outDir '0x88DE5C40.depth_of_field_blur.pcps') `
    (Join-Path $nativeDir 'dof_world_clouds.hlsl')
if ($LASTEXITCODE -ne 0) { throw 'volumetric cloud pass failed to compile' }

Write-Host "Volumetric cloud pass built in $outDir"
