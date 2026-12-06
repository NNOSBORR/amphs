param(
    [string]$GameRoot = 'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive',
    [string]$Destination = 'D:\AMPHS - Ceus Animados - 2026-09-22'
)
$ErrorActionPreference = 'Stop'
$source = Join-Path $GameRoot 'game\csgo\materials\skybox\anim'
$destinationRoot = [IO.Path]::GetFullPath($Destination)
if (Test-Path -LiteralPath $destinationRoot) { throw "Destination already exists: $destinationRoot" }
$files = @(Get-ChildItem -LiteralPath $source -File | Where-Object { $_.Extension -eq '.vtex_c' -or $_.Name -like '*.LICENSE.md' })
$textures = @($files | Where-Object Extension -eq '.vtex_c')
if ($textures.Count -eq 0) { throw 'No compiled animated skies found.' }
$sets = $textures | Group-Object { $_.Name -replace '_f\d+(?:_.*)?\.vtex_c$', '' }
foreach ($set in $sets) {
    if ($set.Count -lt 2) { throw "Incomplete animated set: $($set.Name)" }
}
$target = Join-Path $destinationRoot 'game\csgo\materials\skybox\anim'
New-Item -ItemType Directory -Path $target -Force | Out-Null
$manifest = foreach ($file in $files) {
    $output = Join-Path $target $file.Name
    Copy-Item -LiteralPath $file.FullName -Destination $output
    $sourceHash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    $outputHash = (Get-FileHash -LiteralPath $output -Algorithm SHA256).Hash
    if ($sourceHash -ne $outputHash) { throw "Copy verification failed: $($file.Name)" }
    [pscustomobject]@{Path="game/csgo/materials/skybox/anim/$($file.Name)";Bytes=$file.Length;SHA256=$outputHash}
}
$manifest | Export-Csv -LiteralPath (Join-Path $destinationRoot 'SHA256.csv') -NoTypeInformation -Encoding UTF8
$catalog = ($sets | ForEach-Object { '- ' + $_.Name + ': ' + $_.Count + ' quadros' }) -join "`r`n"
$readme = @"
AMPHS - CEUS ANIMADOS

INSTALACAO
1. Feche o CS2 antes de copiar os arquivos.
2. Na Steam, abra CS2 > Gerenciar > Explorar arquivos locais.
3. Copie a pasta game deste pacote para a pasta Counter-Strike Global Offensive
   aberta pela Steam. Mescle com a pasta game existente.
4. O destino final dos arquivos deve ser:
   <pasta do CS2>\game\csgo\materials\skybox\anim\*.vtex_c
   Nao coloque dentro de game\game nem em AppData.

Neste computador, o destino e:
$source

NO MENU
Abra o CS2, injete o amphs atualizado e abra World > Scene.
Ative animated skybox, abra o popup e escolha animation.
Comece com speed em 30 fps, scale em 1, intensity em 1 e primary color branco.
Os controles rotation x/y/z ajustam a orientacao do ceu em graus.
Aguarde o carregamento dos quadros; conjuntos maiores podem demorar mais.
Se instalar arquivos com o jogo aberto, reinicie o jogo e injete novamente.

CONJUNTOS INCLUIDOS
$catalog

Os nomes originais dos arquivos devem ser preservados. O amphs agrupa
automaticamente os quadros pelo nome <conjunto>_f<numero>.
As texturas ja estao compiladas; nao e preciso instalar o Workshop Tools.
Nao sao necessarios arquivos .vmat separados para estes conjuntos:
o amphs cria os materiais a partir das texturas ao carregar o ceu.

Este pacote contem somente os ceus, sem executavel ou dados de login.
Os creditos e as condicoes de cada conjunto estao nos arquivos *.LICENSE.md
que acompanham as texturas. Preserve esses arquivos ao compartilhar.
SHA256.csv permite conferir a integridade de todos os arquivos copiados.
"@
Set-Content -LiteralPath (Join-Path $destinationRoot 'LEIA-ME.txt') -Value $readme -Encoding UTF8
Write-Output "Verified $($textures.Count) frames in $($sets.Count) sets: $destinationRoot"
