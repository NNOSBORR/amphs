param(
    [string]$Cs2Root = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive',
    [string]$Python = 'python'
)
# Sky objects extra layers (nebula, comet, planets, constellations, satellites, storm, sun):
# generate.py -> resourcecompiler (addon amphs_skyfx_extra) -> embed.py -> resources/particles/skyfx_extra.hpp
# Nothing is deleted; the addon folders are only created/overwritten.
# -game points at game\csgo (NOT the addon: an addon has no gameinfo.gi).
$ErrorActionPreference = 'Stop'
& $Python (Join-Path $PSScriptRoot 'generate.py')
if ($LASTEXITCODE) { throw 'Sky extra source generation failed.' }
$source = Join-Path $PSScriptRoot 'content'
$content = Join-Path $Cs2Root 'content\csgo_addons\amphs_skyfx_extra'
$output = Join-Path $Cs2Root 'game\csgo_addons\amphs_skyfx_extra'
$compiler = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.exe'
New-Item -ItemType Directory -Path $content -Force | Out-Null
Copy-Item -Path (Join-Path $source '*') -Destination $content -Recurse -Force
# Textures first: the particles reference them.
$inputs = @(Get-ChildItem -LiteralPath (Join-Path $source 'materials/particles/amphs_skyfx_extra') -Filter '*.vtex') +
    @(Get-ChildItem -LiteralPath (Join-Path $source 'particles/embedded') -Filter 'sky_*.vpcf')
foreach ($inputFile in $inputs) {
    $relative = $inputFile.FullName.Substring($source.Length + 1)
    & $compiler -nop4 -game (Join-Path $Cs2Root 'game\csgo') -i (Join-Path $content $relative)
    if ($LASTEXITCODE) { throw "Resource compilation failed: $relative" }
}
& $Python (Join-Path $PSScriptRoot 'embed.py') $output
if ($LASTEXITCODE) { throw 'Resource embedding failed.' }
