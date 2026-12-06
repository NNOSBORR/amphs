param(
    [Parameter(Mandatory = $true)][string]$GlbDir,
    [string]$Cs2Root = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive',
    [string]$Python = 'python'
)
# Material blade glow data (skin editor > material glow):
#   1. random-noise template textures -> resourcecompiler (addon amphs_skinfx): their vtex_c header
#      is reused by the DLL for every glow texture (raw I8 mips, no LZ4 since noise is incompressible)
#   2. blade_glow.py: measures the blades, writes assets/skin_glow/glow_pack.bin +
#      project/core/features/changer/skin_glow_pack.hpp + skin_glow_presets.hpp + review sheets
# The DLL rebuilds the textures and writes game\csgo\materials\chams\glow at runtime (skin_glow.cpp);
# nothing is installed into the game folder here. Nothing is deleted.
$ErrorActionPreference = 'Stop'
$content = Join-Path $Cs2Root 'content\csgo_addons\amphs_skinfx\materials\chams\glowtpl'
$output = Join-Path $Cs2Root 'game\csgo_addons\amphs_skinfx\materials\chams\glowtpl'
$compiler = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.exe'
& $Python (Join-Path $PSScriptRoot 'blade_glow.py') --templates $content
if ($LASTEXITCODE) { throw 'Template generation failed.' }
foreach ($vtex in Get-ChildItem -LiteralPath $content -Filter 'amphs_glow_tpl*.vtex') {
    & $compiler -nop4 -game (Join-Path $Cs2Root 'game\csgo') -i $vtex.FullName | Out-Null
    if ($LASTEXITCODE) { throw "Resource compilation failed: $($vtex.Name)" }
}
Push-Location $PSScriptRoot
try {
    & $Python (Join-Path $PSScriptRoot 'blade_glow.py') $GlbDir $output
    if ($LASTEXITCODE) { throw 'Glow data generation failed.' }
} finally { Pop-Location }
