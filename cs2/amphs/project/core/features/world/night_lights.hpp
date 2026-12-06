#pragma once
#include <cstdint>
#include <core/features/world/deep_snow.hpp>

// Night lights (world > scene, abaixo do time of day): de noite as luminarias
// do mapa acendem de verdade. Nao e pos-processo: cada lampada vira uma luz
// dinamica do PROPRIO motor (o mesmo gerenciador keyed do "dynamic light" dos
// players, misc/impl/dlight.cpp), entao o sombreamento e o do jogo (normal
// map, especular, tudo no HDR antes do tonemap/bloom).
//
// De onde vem as lampadas: night_lights_table.hpp, gerado offline por
// tools/nightlights/extract.py a partir dos .vpk dos mapas oficiais:
//   * entidades de luz do mapa (light_omni2/rect/barn/spot) QUENTES — as frias
//     sao preenchimento de luz do dia (janela/ceu) e ficam apagadas de noite;
//   * luminarias (lanternas, arandelas, postes) achadas nas malhas agregadas
//     do mundo (agg_merge_*lamp*, *light*...) — uma luz por instancia.
//
// Gerenciador do motor: 32 entradas no total, divididas com flash de tiro,
// explosao e o dlight dos players (client.dll sub_180AE4490 / find slot
// sub_180AE4720, build 10-11). Por isso so as N luzes mais relevantes perto da
// camera ficam acesas (fade de entrada/saida, histerese) e N encolhe quando o
// dlight dos players esta usando entradas.
//
// Threads: on_frame_stage roda na thread do jogo (frame stage 6, junto do
// dlight); apply_scene_color e chamado pelo hook light_scene_object (render
// workers) e so le atomics.
namespace features::world::night_lights {

    // Frame stage 6 (thread do jogo). `player_dlight_entries` = entradas que o
    // dlight dos players esta segurando (pra nao lotar o gerenciador).
    void on_frame_stage( int player_dlight_entries );
    // Hook light_scene_object: escreve a cor final no objeto de luz se for nosso.
    void apply_scene_color( std::uintptr_t object );
    // Lampadas alem das 32 dlights do motor: pass de shader no meio do frame
    // (postfx_depth, mesmo ponto/contexto da neve funda). gpu_wanted liga o pass.
    [[nodiscard]] bool gpu_wanted( );
    bool draw_gpu( const deep_snow::draw_ctx& ctx );
    // cheat::level_shutdown: devolve as entradas enquanto o scene system vive.
    void on_level_shutdown( );

    struct status
    {
        int map_lights{ -1 };   // -1 = mapa fora da tabela
        int fixtures{};
        int active{};           // entradas nossas no motor agora
        int budget{};           // N efetivo neste frame
        float night{};          // 0..1 (auto: escuridao do time of day / world color)
    };
    [[nodiscard]] status get_status( );

} // namespace features::world::night_lights
