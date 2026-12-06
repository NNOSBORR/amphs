param(
    [string]$Cs2Root = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive',
    [string]$Python = 'python'
)
# Blood color: generate (stock blood decompiled + recolorable copies, written straight into the
# addon content folder amphs_bloodfx) -> resourcecompiler -> bloodfx.hpp.
# Nothing is deleted; the addon folders are only created/overwritten.
$ErrorActionPreference = 'Stop'
$env:CS2_DIR = $Cs2Root
& $Python (Join-Path $PSScriptRoot 'generate.py')
if ($LASTEXITCODE) { throw 'Blood source generation failed.' }
$content = Join-Path $Cs2Root 'content\csgo_addons\amphs_bloodfx'
$output = Join-Path $Cs2Root 'game\csgo_addons\amphs_bloodfx'
$compiler = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.exe'
# textures -> materials -> leaf systems -> roots (generate.py writes the order)
foreach ($relative in Get-Content -LiteralPath (Join-Path $content 'compile_order.txt')) {
    if (-not $relative) { continue }
    & $compiler -nop4 -game (Join-Path $Cs2Root 'game\csgo') -i (Join-Path $content $relative)
    if ($LASTEXITCODE) { throw "Resource compilation failed: $relative" }
}
& $Python (Join-Path $PSScriptRoot 'embed.py') $output
if ($LASTEXITCODE) { throw 'Resource embedding failed.' }
