param(
    [Parameter(Mandatory = $true)][string]$GlbDir,
    [string]$Cs2Root = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive',
    [string]$Python = 'python'
)
# Blade UV masks: blade_masks.py -> resourcecompiler (addon amphs_skinfx) -> game\csgo\materials\chams.
# Nothing is deleted; folders are only created/overwritten.
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    & $Python (Join-Path $PSScriptRoot 'blade_masks.py') $GlbDir
    if ($LASTEXITCODE) { throw 'Mask generation failed.' }
} finally { Pop-Location }
$source = Join-Path $PSScriptRoot 'content\materials\chams'
$content = Join-Path $Cs2Root 'content\csgo_addons\amphs_skinfx\materials\chams'
$output = Join-Path $Cs2Root 'game\csgo_addons\amphs_skinfx\materials\chams'
$install = Join-Path $Cs2Root 'game\csgo\materials\chams'
$compiler = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.exe'
New-Item -ItemType Directory -Path $content, $install -Force | Out-Null
Copy-Item -Path (Join-Path $source 'amphs_blade_*') -Destination $content -Force
foreach ($vtex in Get-ChildItem -LiteralPath $content -Filter 'amphs_blade_*.vtex') {
    & $compiler -nop4 -game (Join-Path $Cs2Root 'game\csgo') -i $vtex.FullName
    if ($LASTEXITCODE) { throw "Resource compilation failed: $($vtex.Name)" }
}
Copy-Item -Path (Join-Path $output 'amphs_blade_*.vtex_c') -Destination $install -Force
Get-ChildItem -LiteralPath $install -Filter 'amphs_blade_*.vtex_c' | Select-Object Name, Length
