param([int]$Frames=240,[int]$Width=2048)
$ErrorActionPreference='Stop'
& "$PSScriptRoot\make_set.ps1" -Shader "$PSScriptRoot\shaders\storm.hlsl" -Set anim_storm -Frames $Frames -Width $Width
if ($LASTEXITCODE -ne 0) { throw 'Storm generation failed' }
