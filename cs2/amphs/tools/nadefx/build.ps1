param(
    [string]$Cs2Root = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive',
    [string]$Python = 'python'
)
# Grenade trail styles: generate -> resourcecompiler (addon amphs_nadefx) -> nadefx.hpp.
# Nothing is deleted; the addon folders are only created/overwritten.
$ErrorActionPreference = 'Stop'
& $Python -B (Join-Path $PSScriptRoot 'generate.py')
if ($LASTEXITCODE) { throw 'Grenade trail source generation failed.' }
$source = Join-Path $PSScriptRoot 'content'
$content = Join-Path $Cs2Root 'content\csgo_addons\amphs_nadefx'
$output = Join-Path $Cs2Root 'game\csgo_addons\amphs_nadefx'
$compiler = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.exe'
New-Item -ItemType Directory -Path $content -Force | Out-Null
Copy-Item -Path (Join-Path $source '*') -Destination $content -Recurse -Force
foreach ($inputFile in Get-ChildItem -LiteralPath (Join-Path $source 'particles/embedded') -Filter 'nade_trail_*.vpcf') {
    $relative = $inputFile.FullName.Substring($source.Length + 1)
    & $compiler -nop4 -game (Join-Path $Cs2Root 'game\csgo') -i (Join-Path $content $relative)
    if ($LASTEXITCODE) { throw "Resource compilation failed: $relative" }
}
& $Python -B (Join-Path $PSScriptRoot 'embed.py') $output
if ($LASTEXITCODE) { throw 'Resource embedding failed.' }
