<#
  Gera um set de céu animado COMPLETO, do shader até o jogo:

    shader .hlsl
      -> skyrender  : quadros equiretangulares 2:1 (.png) no addon de content
      -> .vmat      : um por quadro, shader sky.vfx
      -> resourcecompiler : panorama -> cubemap BC6H (.vtex_c)
      -> copia para game/csgo/materials/skybox/anim/
      -> aparece na lista "animated skybox" do menu

  O nome segue a convenção que o discover_anim_skyboxes espera: <set>_f<NNN>.
  O prefixo "anim_" é removido na exibição, então "anim_gargantua" aparece
  como "Gargantua".

  Uso:
    powershell -ExecutionPolicy Bypass -File make_set.ps1 -Shader shaders\blackhole.hlsl -Set anim_gargantua -Frames 120 -Width 2048

  VRAM: cada quadro é um cubemap residente. Largura 2048 -> cubemap 512² -> ~2 MB
  por quadro (120 quadros = ~240 MB). Largura 1024 -> 256² -> ~0.5 MB (120 = ~60 MB).
  O slider "memory" no menu (stride) reduz isso sem recompilar nada.
#>
param(
    [Parameter(Mandatory = $true)][string]$Shader,
    [Parameter(Mandatory = $true)][string]$Set,
    [int]$Frames = 120,
    [int]$Width  = 2048,
    [string]$CS2 = "F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive",
    [string]$Addon = "meu_ceu",
    [switch]$SkipRender,
    [string]$PostShader
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path

$exe      = Join-Path $root 'bin\skyrender.exe'
$content  = "$CS2\content\csgo_addons\$Addon\materials\skybox\anim"
$compiled = "$CS2\game\csgo_addons\$Addon\materials\skybox\anim"
$dest     = "$CS2\game\csgo\materials\skybox\anim"
$rc       = "$CS2\game\bin\win64\resourcecompiler.exe"

foreach ($p in @($exe, $rc)) { if (-not (Test-Path $p)) { throw "não encontrado: $p" } }
if (-not (Test-Path $content)) { New-Item -ItemType Directory -Path $content -Force | Out-Null }
if (-not (Test-Path $dest))    { throw "destino não existe: $dest" }

$digits = if ($Frames -gt 100) { 3 } else { 2 }

# --- 1. quadros -----------------------------------------------------------
if (-not $SkipRender) {
    Write-Host "[1/4] renderizando $Frames quadros ($Width x $($Width/2))..."
    $renderArgs = @('-shader', $Shader, '-set', $Set, '-out', $content,
                    '-frames', $Frames, '-w', $Width, '-start', 0, '-digits', $digits)
    if ($PostShader) { $renderArgs += @('-post', $PostShader) }
    & $exe @renderArgs
    if ($LASTEXITCODE -ne 0) { throw "skyrender falhou" }
}

# --- 2. materiais ---------------------------------------------------------
Write-Host "[2/4] escrevendo $Frames .vmat..."
for ($i = 0; $i -lt $Frames; $i++) {
    $n = "{0}_f{1}" -f $Set, $i.ToString("D$digits")
    $vmat = @"
// gerado por make_set.ps1
Layer0
{
	shader "sky.vfx"
	SkyTexture "materials/skybox/anim/$n.png"
	g_flBrightnessExposureBias "0.000000"
	g_flRenderOnlyExposureBias "0.000000"
}
"@
    [System.IO.File]::WriteAllText("$content\$n.vmat", $vmat)
}

# --- 3. compilação --------------------------------------------------------
# -game aponta para csgo, NÃO para o addon: o addon não tem gameinfo.gi (usa
# addoninfo.txt), e o compilador deriva o search path do caminho de content.
Write-Host "[3/4] resourcecompiler (leva alguns minutos)..."
Push-Location "$CS2\game\bin\win64"
& $rc -nop4 -game "$CS2\game\csgo" -i "$content\${Set}_f*.vmat" 2>&1 | Select-String -Pattern 'OK:|ERROR|failed' | Select-Object -Last 5
$rcCode = $LASTEXITCODE
Pop-Location
if ($rcCode -ne 0) { throw "resourcecompiler falhou (exit $rcCode)" }

# --- 4. instalação --------------------------------------------------------
# Só os .vtex_c: é o que o discover_anim_skyboxes varre. Os .vmat_c ficam no
# addon, o cheat cria o material dele próprio em runtime.
Write-Host "[4/4] copiando .vtex_c para o jogo..."
$produced = Get-ChildItem "$compiled\${Set}_f*.vtex_c" -ErrorAction SilentlyContinue
if (-not $produced) { throw "nenhum .vtex_c gerado em $compiled" }
$produced | Copy-Item -Destination $dest -Force

$mb = [math]::Round((($produced | Measure-Object -Property Length -Sum).Sum) / 1MB, 1)
Write-Host ""
Write-Host "[+] '$Set': $($produced.Count) quadros, $mb MB em disco"
Write-Host "    VRAM depende das dimensoes/formato dos cubemaps, nao do tamanho comprimido em disco."
Write-Host "    instalado em $dest"
Write-Host "    reinjete e procure na lista 'animated skybox'"
