param([string]$Cs2Root = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive')
$ErrorActionPreference = 'Stop'
$badgeAssets = Join-Path $PSScriptRoot '..\assets'
$badgeContent = Join-Path $Cs2Root 'content\csgo_addons\amphs_badge\panorama\images\icons\amphs'
$badgeOutput = Join-Path $Cs2Root 'game\csgo_addons\amphs_badge\panorama\images\icons\amphs\badge-v2_png.vtex_c'
$badgeCompiler = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.exe'
New-Item -ItemType Directory -Path $badgeContent -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $badgeAssets 'amphs-badge.png') -Destination (Join-Path $badgeContent 'badge-v2.png')
Copy-Item -LiteralPath (Join-Path $badgeAssets 'amphs-badge.vtex') -Destination (Join-Path $badgeContent 'badge-v2_png.vtex')
& $badgeCompiler -nop4 -game (Join-Path $Cs2Root 'game\csgo') -i (Join-Path $badgeContent 'badge-v2_png.vtex')
if ($LASTEXITCODE -ne 0) { throw 'Badge texture compilation failed.' }
Copy-Item -LiteralPath $badgeOutput -Destination (Join-Path $badgeAssets 'amphs-badge.vtex_c')
