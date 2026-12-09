$ErrorActionPreference = 'Stop'

$fxc = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x86\fxc.exe'
$nativeDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$gameRoot = Split-Path -Parent (Split-Path -Parent $nativeDir)

$profiles = @(
    @{ Folder='Clouds_Rooftop'; Start='0.000'; End='0.060'; Scale='0.66'; DensityStart='0.545'; DensityEnd='0.655'; Opacity='0.98' },
    @{ Folder='Clouds_Low';     Start='0.018'; End='0.105'; Scale='0.69'; DensityStart='0.555'; DensityEnd='0.665'; Opacity='0.96' },
    @{ Folder='Clouds_Medium';  Start='0.045'; End='0.170'; Scale='0.72'; DensityStart='0.565'; DensityEnd='0.675'; Opacity='0.94' },
    @{ Folder='Clouds_High';    Start='0.105'; End='0.260'; Scale='0.76'; DensityStart='0.575'; DensityEnd='0.685'; Opacity='0.92' }
)

foreach ($profile in $profiles) {
    $outDir = Join-Path $gameRoot ('exWoS\' + $profile.Folder + '\GAME')
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    $defines = @(
        '/D', ('CLOUD_HORIZON_START=' + $profile.Start),
        '/D', ('CLOUD_HORIZON_END=' + $profile.End),
        '/D', ('CLOUD_SCALE=' + $profile.Scale),
        '/D', ('CLOUD_DENSITY_START=' + $profile.DensityStart),
        '/D', ('CLOUD_DENSITY_END=' + $profile.DensityEnd),
        '/D', ('CLOUD_OPACITY=' + $profile.Opacity)
    )

    & $fxc /nologo /T ps_3_0 /E main /O3 @defines /Fo (Join-Path $outDir '0x141587C0.skybox.pcps') (Join-Path $nativeDir 'skybox_clouds.hlsl')
    if ($LASTEXITCODE -ne 0) { throw ($profile.Folder + ' skybox compile failed') }
    & $fxc /nologo /T ps_3_0 /E main /O3 @defines /Fo (Join-Path $outDir '0x943648A9.rvb_skybox.pcps') (Join-Path $nativeDir 'rvb_skybox_clouds.hlsl')
    if ($LASTEXITCODE -ne 0) { throw ($profile.Folder + ' rvb skybox compile failed') }
}

Write-Host 'Four exWoS cloud-height profiles built.'
