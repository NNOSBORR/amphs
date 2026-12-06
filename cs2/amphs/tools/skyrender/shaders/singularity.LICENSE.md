# Singularity — atribuição e adaptação

Baseado em **"Singularity [381]"** de **Xor (@XorDev)**, publicado em 2025-03-06:
https://www.shadertoy.com/view/3csSWB

Autor: https://www.shadertoy.com/user/Xor

O cabeçalho do original credita otimizações de code-golf a **FabriceNeyret2**,
**dean_the_coder** e **iq**. O comentário "Feel free to code golf!" é um convite a
encurtar o código, não uma concessão de licença.

Nenhuma licença própria foi declarada no fonte inspecionado. O padrão do ShaderToy é
**CC BY-NC-SA 3.0 Unported**, conforme https://www.shadertoy.com/terms (consultado em
2026-09-09).

Licença: https://creativecommons.org/licenses/by-nc-sa/3.0/
Texto legal: https://creativecommons.org/licenses/by-nc-sa/3.0/legalcode

O `singularity.hlsl` adaptado e os assets `anim_singularity` gerados a partir dele
mantêm CC BY-NC-SA 3.0. Preserve esta atribuição, identifique as modificações e
mantenha a mesma licença ao compartilhar a adaptação. **A cláusula NC não permite uso
comercial sem autorização separada dos titulares.** Nenhum endosso é implícito; o
restante do código do projeto não é relicenciado por este aviso.

## Mudanças feitas em 2026-09-09

Porte de GLSL para HLSL. As `mat2` do original são column-major e foram transpostas
explicitamente; as constantes `cos(t+33)` e `cos(t+11)` da rotação foram mantidas cruas
em vez de substituídas por `-sin`/`+sin`, porque a defasagem de ~0,013 rad entre elas é
o que dá a assimetria do espiral.

O plano de tela do original foi substituído por uma **projeção estereográfica do céu**
em torno de uma direção escolhida (convenção Z-up do Source). A estereográfica é
conforme, então o espiral logarítmico, o disco de acreção e o realce de borda mantêm a
forma exata do original na região que se olha. O campo distante do original cresce como
`exp(0.6*c.x)` sem limite — num plano de tela isso nunca aparece, mas numa esfera
estouraria metade da abóbada em branco puro; o raio no plano passa por um teto `tanh`,
que é identidade perto do centro e não deforma o disco.

Uma imagem 2D não periódica não cobre a esfera de forma contínua: qualquer mapeamento
em disco colapsa o círculo externo inteiro no antípoda. Em vez de aceitar esse ponto de
pinça, o campo apaga para espaço vazio numa banda angular antes de chegar lá, então a
região vira preto uniforme e a descontinuidade deixa de existir.

A animação de tempo aberto virou ciclo fechado: a rotação do log-espiral e a fase das
9 ondas passaram a ser múltiplos inteiros de 2π sobre `frac(iLoop)`. Como `frac(1.0)`
é exatamente `0.0`, a costura do flipbook é bit-idêntica por construção, sem depender
de comparação por pixel. O original anda 0,2 rad/s no giro e 1,0 rad/s nas ondas
(razão 1:5); reproduzir essa razão exigiria um loop de ~31 s (~940 cubemaps), então o
número de voltas e de ciclos virou parâmetro de ritmo — qualquer par de inteiros fecha
a costura igual.

A saída display-referred do ShaderToy é convertida para linear antes do exportador PNG
aplicar a codificação sRGB, para a gamma não entrar duas vezes e levantar o preto do
centro para cinza.

O resultado é um skybox: tem perspectiva ao olhar em volta, mas não é geometria
percorrível e não tem paralaxe posicional.
