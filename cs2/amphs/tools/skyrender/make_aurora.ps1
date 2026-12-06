param([int]$Frames=180,[int]$Width=1024,
    [string]$CS2='F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive')
$ErrorActionPreference='Stop'
# Reuse the project's licensed Boreal shader with the comet disabled: shooting
# stars remain independently selectable in Particles World.
$auroraShader = Join-Path $env:TEMP 'amphs-aurora-borealis.hlsl'
$shaderSource = "#define BOREAL_COMET 0`n#define BOREAL_MOON 0`n#define BOREAL_SWAY 1`n" + [IO.File]::ReadAllText("$PSScriptRoot/shaders/boreal.hlsl")
[IO.File]::WriteAllText($auroraShader, $shaderSource)
& "$PSScriptRoot/make_set.ps1" -Shader $auroraShader -Set anim_aurora_borealis -Frames $Frames -Width $Width -CS2 $CS2
if ($LASTEXITCODE -ne 0) { throw 'Aurora generation failed' }
Copy-Item -LiteralPath "$PSScriptRoot/shaders/boreal.LICENSE.md" -Destination "$CS2/game/csgo/materials/skybox/anim/aurora-borealis.LICENSE.md" -Force
