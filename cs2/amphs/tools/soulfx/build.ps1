param(
    [string]$Cs2Root = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive',
    [string]$Python = 'python'
)
# Soul kill effects: generate -> resourcecompiler (addon amphs_soulfx) -> soulfx.hpp.
# Nothing is deleted; the addon folders are only created/overwritten.
$ErrorActionPreference = 'Stop'
& $Python (Join-Path $PSScriptRoot 'generate.py')
if ($LASTEXITCODE) { throw 'Soul source generation failed.' }
$source = Join-Path $PSScriptRoot 'content'
$content = Join-Path $Cs2Root 'content\csgo_addons\amphs_soulfx'
$output = Join-Path $Cs2Root 'game\csgo_addons\amphs_soulfx'
$compiler = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.exe'
New-Item -ItemType Directory -Path $content -Force | Out-Null
Copy-Item -Path (Join-Path $source '*') -Destination $content -Recurse -Force
# Textures first: the particle compile resolves their references.
$inputs = @(Get-ChildItem -LiteralPath (Join-Path $source 'materials/particles/amphs_soulfx') -Filter '*.vtex') +
    @(Get-ChildItem -LiteralPath (Join-Path $source 'particles/embedded') -Filter 'soul_*.vpcf')
foreach ($inputFile in $inputs) {
    $relative = $inputFile.FullName.Substring($source.Length + 1)
    & $compiler -nop4 -game (Join-Path $Cs2Root 'game\csgo') -i (Join-Path $content $relative)
    if ($LASTEXITCODE) { throw "Resource compilation failed: $relative" }
}
& $Python (Join-Path $PSScriptRoot 'embed.py') $output
if ($LASTEXITCODE) { throw 'Resource embedding failed.' }
