# Boreal Starry Night — atribuição e licença

Baseado em **"Boreal Starry Night"** de **BrutPitt (Michele Morrone)**, publicado em
2019-03-08: https://www.shadertoy.com/view/3slXDB

Autor: https://www.shadertoy.com/user/BrutPitt · https://michelemorrone.eu
Fonte standalone (WebGL): https://github.com/BrutPitt/BorealStarryNight

O fonte declara **licença própria**, que prevalece sobre o padrão do ShaderToy:
**BSD 2-Clause**. Diferente dos demais céus deste projeto, ela é **permissiva e não tem
cláusula NC** — uso comercial é permitido, desde que o aviso de copyright, a lista de
condições e o disclaimer sejam preservados. É por isso que este arquivo reproduz o
texto integral da licença abaixo.

## Licença original (texto integral)

```
Copyright (c) 2018-2024 Michele Morrone
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

Nenhum endosso é implícito. O restante do código do projeto não é relicenciado por este
aviso.

## Mudanças feitas em 2026-09-09

Porte de GLSL para HLSL. O ruído de valor, o fbm de 5 oitavas (com as escalas
2.02/2.03/2.01/2.04 do original, deliberadamente fora de 2.0 para não alinhar o
lattice), o `borealCloud`, o `smoothCloud`, as atenuações cruzadas entre aurora, lua,
halo e brilho, e o volume "Star Nest" estão preservados.

**Chão removido.** O original multiplica a cena inteira por uma silhueta de terreno.
Num skybox isso seria chão pintado no céu, com a geometria do mapa passando na frente;
foi trocado por um apagamento simétrico em torno do horizonte.

**Elevação em vez de altura de tela.** O original é uma vista do céu a partir do solo,
então `position.y` de tela mapeia para elevação de forma quase direta — os limiares de
atenuação (`.5`/`.35`/`.27`) e os do brilho de horizonte (`.45`/`.585`/`.67`) entraram
sem reescala. A correspondência é aproximada, não exata: no original `position.y = 0`
fica **abaixo** do horizonte visível (dentro do terreno, em torno de 0,2), então as
transições aqui caem um pouco mais alto no céu do que na referência.

**Aurora reancorada em coordenadas cilíndricas.** A cortina do original vem de
`coord = ((position.x-0.5)/position.y, 1/(position.y+0.2))`, que não é periódico em
azimute — usado direto num equiretangular, cortaria a aurora ao meio na emenda de
longitude. Aqui `p.xy` percorre um círculo, o que a torna periódica por construção, e o
raio cresce perto do horizonte, reproduzindo o leque que no original vinha de dividir
x pela altura de tela. Verificado por pixel contra a emenda: delta médio 1,45/255 entre
as colunas vizinhas do wrap, **abaixo** do delta médio entre colunas adjacentes
internas (1,85/255), cuja distribuição chega a 232.

**Animação fechada em loop.** O original empurra o tempo no eixo z do ruído, e valor de
ruído não é periódico em z — não fecha. Aqui cada uma das 4 camadas gira um número
**inteiro** de voltas em azimute por ciclo (1, −2, 3, −1): cada camada sozinha é
exatamente periódica, e como as taxas diferem a soma morfa em vez de só deslizar. Mesma
ideia das voltas inteiras do `gargantua2`, sem crossfade.

**Lua, cometa e campo de estrelas reconstruídos em espaço angular.** Os três eram
espaço de tela no original. A lua virou disco angular com o crescente escalado pelo
raio; o rastro do cometa virou distância geodésica a um arco de grande círculo, com N
passagens inteiras por ciclo; e o campo de estrelas trocou `nrand3(uv * iResolution.x)`
— hash **por pixel**, dependente da resolução — por células ancoradas na face do cubo,
com largura mínima amarrada ao tamanho angular do texel. Sem essa troca as estrelas
viravam chuvisco e mudavam de aparência a cada largura de render.

**`FRACTAL_SKY` não foi portado.** Já vem desligado no original e usa
`fract(sin(iTime)*4373.11)` por quadro, que é ruído branco temporal e não fecha ciclo
de forma alguma.

A saída display-referred é convertida para linear antes do exportador PNG aplicar sRGB,
para a gamma não entrar duas vezes.
