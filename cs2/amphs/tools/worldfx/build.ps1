param(
    [string]$Cs2Root = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive',
    [string]$Python = 'python',
    [string]$Node = 'node',
    [string]$SharpModule = 'sharp'
)
$ErrorActionPreference = 'Stop'
& $Python (Join-Path $PSScriptRoot 'generate.py')
if ($LASTEXITCODE) { throw 'Particle source generation failed.' }
& $Python (Join-Path $PSScriptRoot 'generate_sky.py')
if ($LASTEXITCODE) { throw 'Sky source generation failed.' }
& $Node (Join-Path $PSScriptRoot 'rasterize.cjs') $SharpModule
if ($LASTEXITCODE) { throw 'SVG rasterization failed.' }
$source = Join-Path $PSScriptRoot 'content'
$content = Join-Path $Cs2Root 'content\csgo_addons\amphs_worldfx'
$output = Join-Path $Cs2Root 'game\csgo_addons\amphs_worldfx'
$compiler = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.exe'
New-Item -ItemType Directory -Path $content -Force | Out-Null
Copy-Item -Path (Join-Path $source '*') -Destination $content -Recurse -Force
$inputs = @(Get-ChildItem -LiteralPath (Join-Path $source 'materials/particles/amphs_world_v2') -Filter '*.vtex') +
    @(Get-ChildItem -LiteralPath (Join-Path $source 'materials/particles/amphs_sky_v1') -Filter '*.vtex') +
    @(Get-ChildItem -LiteralPath (Join-Path $source 'particles/embedded') -Filter '*.vpcf')
foreach ($inputFile in $inputs) {
    $relative = $inputFile.FullName.Substring($source.Length + 1)
    & $compiler -nop4 -game (Join-Path $Cs2Root 'game\csgo') -i (Join-Path $content $relative)
    if ($LASTEXITCODE) { throw "Resource compilation failed: $relative" }
}
& $Python (Join-Path $PSScriptRoot 'embed.py') $output
if ($LASTEXITCODE) { throw 'Resource embedding failed.' }
