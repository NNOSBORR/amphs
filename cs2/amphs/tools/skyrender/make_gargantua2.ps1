# Regenerate the installed Gargantua slot from the licensed two-pass adaptation.
# Back up existing anim_gargantua assets before running this replacement build.
param([int]$Frames = 120, [int]$Width = 4096)
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\make_set.ps1" -Shader "$PSScriptRoot\shaders\gargantua2.hlsl" `
    -PostShader "$PSScriptRoot\shaders\gargantua2_post.hlsl" `
    -Set anim_gargantua -Frames $Frames -Width $Width
