$ErrorActionPreference = 'Stop'

$fxc = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x86\fxc.exe'
$nativeDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$outputDir = Join-Path $nativeDir 'build'
New-Item -ItemType Directory -Force -Path $outputDir | Out-Null

& $fxc /nologo /T ps_3_0 /E main /O3 /Fo (Join-Path $outputDir '0x141587C0.skybox.pcps') (Join-Path $nativeDir 'skybox_clouds.hlsl')
if ($LASTEXITCODE -ne 0) { throw 'skybox_clouds.hlsl failed to compile' }

& $fxc /nologo /T ps_3_0 /E main /O3 /Fo (Join-Path $outputDir '0x943648A9.rvb_skybox.pcps') (Join-Path $nativeDir 'rvb_skybox_clouds.hlsl')
if ($LASTEXITCODE -ne 0) { throw 'rvb_skybox_clouds.hlsl failed to compile' }

& $fxc /nologo /T ps_3_0 /E main /O3 /Fo (Join-Path $outputDir '0x88DE5C40.depth_of_field_blur.pcps') (Join-Path $nativeDir 'dof_world_clouds.hlsl')
if ($LASTEXITCODE -ne 0) { throw 'dof_world_clouds.hlsl failed to compile' }

& $fxc /nologo /T ps_3_0 /E main /O3 /Fo (Join-Path $outputDir '0x072A8139.bloom.pcps') (Join-Path $nativeDir 'bloom_world_clouds.hlsl')
if ($LASTEXITCODE -ne 0) { throw 'bloom_world_clouds.hlsl failed to compile' }

Write-Host "Native exWoS shaders built in $outputDir"
