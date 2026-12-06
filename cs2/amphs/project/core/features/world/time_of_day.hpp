#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

// Time of day (world > scene): ciclo dia/noite + night mode. NAO tem sistema
// proprio de render — e uma camada de override aplicada nos MESMOS pontos onde
// skybox color / world color / lighting / sun direction / fog / bloom ja
// escrevem (scene.cpp), multiplicando/misturando o valor final. Os settings do
// usuario nunca sao escritos.
//
// Threads: update() roda na thread do jogo (frame stage 7, 1x por frame) e
// publica um snapshot num anel; os hooks de render (worker threads) so leem
// active() + current(). Desligado (e terminado o fade de saida), active() e
// false e todos os hooks seguem exatamente o caminho de antes.
namespace features::world::time_of_day {

    // Mesma ordem do combo do menu e do valor salvo em "time of day".
    enum mode : int { off, dawn, noon, sunset, night, midnight, cycle, k_mode_count };

    struct state
    {
        float weight{};                                   // strength * fade (0..1)
        // Multiplicadores ja pesados por `weight` (1 = mapa original).
        std::array<float, 3> sky{ 1.0f, 1.0f, 1.0f };    // tint do descriptor do ceu + nuvens
        std::array<float, 3> world{ 1.0f, 1.0f, 1.0f };  // cor da primitiva / records agregados
        std::array<float, 3> sun_light{ 1.0f, 1.0f, 1.0f }; // cor do light_environment
        float sun_disc{ 1.0f };                           // sprite do sol (0 = some a noite)
        // Sol: pitch ALVO cru (o consumidor mistura com o angulo base por
        // `weight`); yaw ja pesado (somado ao yaw base).
        float sun_pitch{ 60.0f };
        float sun_yaw_offset{};
        // Fog: quantidade ja pesada (0..1) e cor crua (0..1).
        float fog{};
        std::array<float, 3> fog_color{};
        // Reforco de bloom ja pesado (0..1).
        float bloom{};
    };

    // Thread do jogo, 1x por frame.
    void update( );
    // cheat::level_shutdown (via scene): solta o cache de cor das luzes.
    void on_level_shutdown( );

    inline std::atomic<bool> g_active{};
    [[nodiscard]] inline bool active( ) { return g_active.load( std::memory_order_acquire ); }
    // Copia do ultimo snapshot publicado (barato: ~25 floats).
    [[nodiscard]] state current( );

    // Cor do sol (light scene object +0xE4). Chamado so para objetos que ja
    // passaram no is_sun_light_frame. `user_color` = cor absoluta do toggle
    // "lighting" (nullptr = usar a cor original do mapa, cacheada por objeto).
    void apply_sun_color( std::uintptr_t object, const std::array<float, 3>* user_color, const state& s );
    // Com o time of day inativo: devolve a cor original se ainda e a nossa.
    void release_sun_color( std::uintptr_t object );
    [[nodiscard]] bool has_sun_color_slots( );

    [[nodiscard]] inline std::array<float, 3> tint( std::array<float, 3> base, const std::array<float, 3>& m )
    {
        for ( std::size_t i = 0; i < 3; ++i ) base[ i ] *= m[ i ];
        return base;
    }

    // RGBA8 (r no byte baixo, layout do xdraw::color): multiplica rgb, alpha
    // escalado por `alpha_scale` (1 = intacto).
    [[nodiscard]] inline std::uint32_t tint_rgba( std::uint32_t rgba, const std::array<float, 3>& m, float alpha_scale = 1.0f )
    {
        const auto channel = []( std::uint32_t v, float k ) -> std::uint32_t {
            const auto scaled = static_cast<float>( v ) * ( std::isfinite( k ) ? k : 1.0f );
            return static_cast<std::uint32_t>( std::clamp( scaled + 0.5f, 0.0f, 255.0f ) );
        };
        const auto r = channel( rgba & 0xFFu, m[ 0 ] );
        const auto g = channel( ( rgba >> 8 ) & 0xFFu, m[ 1 ] );
        const auto b = channel( ( rgba >> 16 ) & 0xFFu, m[ 2 ] );
        const auto a = alpha_scale == 1.0f ? ( ( rgba >> 24 ) & 0xFFu ) : channel( ( rgba >> 24 ) & 0xFFu, alpha_scale );
        return r | ( g << 8 ) | ( b << 16 ) | ( a << 24 );
    }

} // namespace features::world::time_of_day
