#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <utilities/math/math.hpp>
#include "sky_objects_types.hpp"

namespace features::world {

    // RETIRADO 2026-10-06 (nao ficou bom): fora do menu e o runtime solta tudo
    // mesmo com config antiga ligada. Codigo/config/assets mantidos; pra voltar
    // e so false aqui.
    inline constexpr bool k_sky_objects_retired{ true };

    // Sky objects (world > scene): uma particula embutida por camada ligada
    // (stars, shooting stars, aurora, moon, clouds, galaxy). Tudo na thread do
    // jogo: on_frame_stage (stage 7, sem gate de local — limpa sozinho) e
    // release (level shutdown). Mesmo ciclo de vida provado do weather.cpp.
    class sky_objects
    {
    public:
        void on_frame_stage( );
        // Stage 12 depois do FSN (logo apos g_view.update_matrix): reenvia so o
        // CP0 com o olho da matriz do frame que vai pra tela. O stage 7 le a
        // matriz do frame ANTERIOR (publicada no stage 12 dele).
        void on_render_stage( );
        void release( );

    private:
        static constexpr std::uint32_t invalid_effect_index{ static_cast<std::uint32_t>( -1 ) };

        struct particle_state
        {
            std::uint32_t effect_index{ invalid_effect_index };
            std::uintptr_t manager{};
            std::chrono::steady_clock::time_point next_attempt{};
            unsigned failures{};
            bool faulted{};
            bool selected{};
            // CP3 desta instancia (fixo enquanto vive: tamanho angular e posicao
            // usam o mesmo raio). 0 = ainda nao criada.
            float radius{};
            // CP0 - olho do ultimo update (domo: (0,0,height); objeto: dir * raio)
            math::vector3 offset{};
            bool has_offset{};
        };

        void create_particle( particle_state& state, std::size_t index, std::uintptr_t manager );
        void update_layer( particle_state& state, std::size_t index, std::uintptr_t manager,
                           const math::vector3& eye, float far_distance );
        [[nodiscard]] static float target_radius( std::size_t index, float far_distance );
        void release_particle( particle_state& state );

        std::array<particle_state, world_sky::k_layer_count> m_layers{};
        float m_last_round_start_time{};
        // Log do far plane so quando muda (>5%).
        float m_logged_far{};
    };

} // namespace features::world
