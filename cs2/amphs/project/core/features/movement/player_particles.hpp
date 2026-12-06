#pragma once
#include <chrono>
#include <cstdint>
#include <utilities/math/math.hpp>

namespace features::movement {

    // Player trail com particulas (misc > movement > player trail, type particles
    // ou line + particles): um efeito embutido (tools/playerfx) solto nos pes do
    // jogador local, igual ao plugin de servidor "PlayerTrails" (!particle N). CP0
    // anda com os pes todo frame; as particulas nascem ali e ficam no mundo, entao
    // o rastro fica pra tras. Emissao proporcional a velocidade; parado / morto = 0
    // e as vivas terminam o lifetime (fade time do trail). Trocar de estilo solta o
    // efeito antigo pra sumir sozinho e cria o novo. Thread do jogo: on_frame_stage
    // (stage 7, junto do grenade trail) e release (level shutdown).
    class player_particles
    {
    public:
        void on_frame_stage( );
        void release( );

    private:
        static constexpr std::uint32_t invalid_effect_index{ static_cast<std::uint32_t>( -1 ) };
        using clock = std::chrono::steady_clock;

        struct effect_state
        {
            std::uint32_t effect_index{ invalid_effect_index };
            std::uintptr_t manager{};
            int style{};
            clock::time_point released_at{};
            float fade_seconds{};
            bool warmed{};                 // 1o update sai sem emissao (CP0 ainda nao estava no lugar)

            [[nodiscard]] bool alive( ) const { return this->effect_index != invalid_effect_index; }
        };

        bool create_effect( effect_state& state, std::uintptr_t manager );
        bool push_controls( effect_state& state, std::uintptr_t manager, const math::vector3& position, float emission );
        void detach( std::uintptr_t manager, const char* reason );
        void destroy( effect_state& state );
        void release_all( const char* reason );

        effect_state m_active{};
        effect_state m_fading{};           // efeito antigo terminando o lifetime
        std::uint32_t m_loaded_styles{};   // bitmask: resource ja carregado neste mapa
        math::vector3 m_last_position{};
        clock::time_point m_last_sample{};
        float m_speed{};                   // u/s suavizado: escala a emissao (espacamento do rastro)
        clock::time_point m_next_attempt{};
        unsigned m_failures{};
        bool m_faulted{};
    };

    inline player_particles g_player_particles{};

} // namespace features::movement
