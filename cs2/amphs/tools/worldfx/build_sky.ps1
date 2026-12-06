param(
    [string]$Cs2Root = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive',
    [string]$Python = 'python'
)
# Sky objects layers: author (generate_sky.py), compile only the sky sources in the
# amphs_worldfx addon, then regenerate worldfx.hpp. Existing world effects are not
# regenerated or recompiled, so their embedded bytes stay identical.
$ErrorActionPreference = 'Stop'
& $Python (Join-Path $PSScriptRoot 'generate_sky.py')
if ($LASTEXITCODE) { throw 'Sky source generation failed.' }
$source = Join-Path $PSScriptRoot 'content'
$content = Join-Path $Cs2Root 'content\csgo_addons\amphs_worldfx'
$output = Join-Path $Cs2Root 'game\csgo_addons\amphs_worldfx'
$compiler = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.exe'
$inputs = @(Get-ChildItem -LiteralPath (Join-Path $source 'materials/particles/amphs_sky_v1') -File) +
    @(Get-ChildItem -LiteralPath (Join-Path $source 'particles/embedded') -Filter 'sky_*.vpcf')
foreach ($inputFile in $inputs) {
    $relative = $inputFile.FullName.Substring($source.Length + 1)
    $target = Join-Path $content $relative
    New-Item -ItemType Directory -Path (Split-Path $target) -Force | Out-Null
    Copy-Item -LiteralPath $inputFile.FullName -Destination $target -Force
}
# Textures first so the particle compile resolves their references.
$ordered = @($inputs | Where-Object Extension -eq '.vtex') + @($inputs | Where-Object Extension -eq '.vpcf')
foreach ($inputFile in $ordered) {
    $relative = $inputFile.FullName.Substring($source.Length + 1)
    & $compiler -nop4 -game (Join-Path $Cs2Root 'game\csgo') -i (Join-Path $content $relative)
    if ($LASTEXITCODE) { throw "Resource compilation failed: $relative" }
}
& $Python (Join-Path $PSScriptRoot 'embed.py') $output
if ($LASTEXITCODE) { throw 'Resource embedding failed.' }
