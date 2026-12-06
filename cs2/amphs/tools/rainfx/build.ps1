param(
    [string]$Cs2Root = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive',
    [string]$Python = 'python'
)
# Rain with ground impact (splash, droplets, ripples, ground mist):
# generate.py -> resourcecompiler (addon amphs_rainfx) -> embed.py -> resources/particles/rainfx.hpp
# Nothing is deleted; the addon folders are only created/overwritten.
# -game points at game\csgo (NOT the addon: an addon has no gameinfo.gi).
$ErrorActionPreference = 'Stop'
& $Python (Join-Path $PSScriptRoot 'generate.py')
if ($LASTEXITCODE) { throw 'Rain fx source generation failed.' }
$source = Join-Path $PSScriptRoot 'content'
$content = Join-Path $Cs2Root 'content\csgo_addons\amphs_rainfx'
$output = Join-Path $Cs2Root 'game\csgo_addons\amphs_rainfx'
$compiler = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.exe'
New-Item -ItemType Directory -Path $content -Force | Out-Null
Copy-Item -Path (Join-Path $source '*') -Destination $content -Recurse -Force
# Textures first: the particles reference them. Children before the parent.
$inputs = @(Get-ChildItem -LiteralPath (Join-Path $source 'materials/particles/amphs_rainfx') -Filter '*.vtex') +
    @(Get-ChildItem -LiteralPath (Join-Path $source 'particles/embedded') -Filter 'rain_*.vpcf' | Sort-Object { $_.Name -like 'rain_fx_v*.vpcf' })
foreach ($inputFile in $inputs) {
    $relative = $inputFile.FullName.Substring($source.Length + 1)
    & $compiler -nop4 -game (Join-Path $Cs2Root 'game\csgo') -i (Join-Path $content $relative)
    if ($LASTEXITCODE) { throw "Resource compilation failed: $relative" }
}
& $Python (Join-Path $PSScriptRoot 'embed.py') $output
if ($LASTEXITCODE) { throw 'Resource embedding failed.' }
