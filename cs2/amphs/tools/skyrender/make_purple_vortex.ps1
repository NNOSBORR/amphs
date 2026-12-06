param([int]$Frames=120,[int]$Width=2048)
$ErrorActionPreference='Stop'
& "$PSScriptRoot\make_set.ps1" -Shader "$PSScriptRoot\shaders\purple_vortex.hlsl" -Set anim_purple_vortex -Frames $Frames -Width $Width
if($LASTEXITCODE -ne 0) { throw 'Purple Vortex generation failed' }
