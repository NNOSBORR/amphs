# Third-party notices

Avisos de código/técnica de terceiros usados no amphs (DLL + AmphsPreview).
Entradas novas vão no fim, com: o que é, de onde veio, onde está no projeto e a licença.

## liquidDX11 — referência do vidro líquido (MIT)

- Origem: https://github.com/poncippg-spec/liquidDX11 (demo DX11 + Dear ImGui). O README declara
  licença MIT para o código original do app em `examples/example_win32_directx11/src`
  (inclui `src/glass/glass.cpp`, `backdrop.cpp`, `surfaces.cpp`, `shaders.h`, `spring.h`); o
  repositório não nomeia um titular de copyright para esse código.
- Uso no amphs (2026-11-10): **referência de técnica, sem cópia de código.** O shader
  `project/external/xdraw/dependencies/glass_ps.hlsl` (+ `glass_ps.inc`) e o caminho
  `draw_list::rect_filled_blurred` / `mark_glass` / `fold_glass_ink` / `update_glass_cb` em
  `project/external/xdraw/xdraw.cpp` são implementação própria. Do demo vieram as ideias:
  SDF de retângulo arredondado por pixel, deslocamento do UV do fundo desfocado numa faixa da
  borda ao longo da normal do SDF, separação cromática amostrando R/G/B com deslocamentos
  diferentes, luz de borda direcional e molas amortecidas nos widgets. O perfil da lente
  (quarto de círculo), o campo de normal com raio inflado, a tinta dobrada no shader e a
  integração analítica das molas são do amphs.
- Se algum trecho do demo vier a ser adaptado de fato, o aviso abaixo tem que ir também num
  comentário no topo do trecho.

```
MIT License

Copyright (c) liquidDX11 authors (https://github.com/poncippg-spec/liquidDX11)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
