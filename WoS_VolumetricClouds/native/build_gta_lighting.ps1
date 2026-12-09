$ErrorActionPreference = 'Stop'

# Builds the cinematic NYC post-process overrides (bloom/tonemap, color_adjust, adapt)
# and installs them into exWoS\GtaStyleLighting\GAME.

$fxc = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x86\fxc.exe'
$nativeDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$gameDir = Split-Path -Parent (Split-Path -Parent $nativeDir)
$modDir = Join-Path $gameDir 'exWoS\GtaStyleLighting\GAME'

New-Item -ItemType Directory -Force -Path $modDir | Out-Null

# Clean cinematic New York look (deep inky blacks, rich vibrance, crisp filmic contrast).
$grade = @(
    '/D', 'WOS_WHITE_POINT=3.60',
    '/D', 'WOS_HIGHLIGHT_BLEACH=0.22',
    '/D', 'WOS_BLEACH_PIVOT=0.76',
    '/D', 'WOS_SHADOW_LIFT=0.0',
    '/D', 'WOS_SATURATION=1.06',
    '/D', 'WOS_VIBRANCE=0.16',
    '/D', 'WOS_FILM_CONTRAST=0.14'
)

$adapt = @(
    '/D', 'WOS_ADAPT_BRIGHTEN=1.25',
    '/D', 'WOS_ADAPT_DARKEN=0.55',
    '/D', 'WOS_ADAPT_MIN=0.060',
    '/D', 'WOS_ADAPT_MAX=3.80'
)

function Build-Shader($source, $output, $defines)
{
    $args = @('/nologo', '/T', 'ps_3_0', '/E', 'main', '/O3') + $defines +
            @('/Fo', (Join-Path $modDir $output), (Join-Path $nativeDir $source))
    & $fxc @args
    if ($LASTEXITCODE -ne 0) { throw "$source failed to compile" }
}

Build-Shader 'bloom_gta.hlsl'        '0x072A8139.bloom.pcps'        $grade
Build-Shader 'color_adjust_gta.hlsl' '0xA7795D69.color_adjust.pcps' $grade
Build-Shader 'adapt_gta.hlsl'        '0x0713CA4A.adapt.pcps'        $adapt

Write-Host "Cinematic NYC lighting shaders installed to $modDir"
