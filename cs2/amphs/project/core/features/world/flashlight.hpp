#pragma once
#include <core/features/world/deep_snow.hpp>

// Flashlight (misc > flashlight, menu em world > effects): cone de luz saindo
// da camera, como a lanterna do primordial (video 10-13): um disco redondo na
// tela, com borda suave, que so aparece nas superficies (chao, parede, caixa)
// e some com a distancia. NAO e dlight do motor (esfera sem direcao: virava
// uma bola gigante na parede e iluminava parede longe) — e um pass de shader
// aditivo no RT HDR da cena, no meio do frame (mesmo ponto das night lights
// por shader / neve funda, postfx_depth.cpp), com posicao/normal vindas da
// profundidade. Tonemap/bloom do jogo pegam por cima.
//
// Threads: on_frame_stage na thread do jogo (frame stage 6, junto do dlight):
// decide se acende (vivo, arma de fogo se "all weapons" desligado) e publica os
// parametros; draw_gpu na thread de render.
namespace features::world::flashlight {

    void on_frame_stage( );
    // Render thread: pass do meio do frame tem algo pra desenhar.
    [[nodiscard]] bool gpu_wanted( );
    bool draw_gpu( const deep_snow::draw_ctx& ctx );

} // namespace features::world::flashlight
