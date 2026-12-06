param([int]$Frames=120,[int]$Width=4096)
$ErrorActionPreference='Stop'
& "$PSScriptRoot\make_set.ps1" -Shader "$PSScriptRoot\shaders\sharingan.hlsl" -Set anim_sharingan -Frames $Frames -Width $Width
if($LASTEXITCODE -ne 0) { throw 'Sharingan generation failed' }
