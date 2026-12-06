#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <vector>
#include <utilities/math/math.hpp>

namespace features::world {

    // Grenade trail (world > grenades > in flight): um efeito de particula
    // embutido (tools/nadefx) por granada em voo. CP0 anda com a granada todo
    // frame; as particulas nascem no CP0 e ficam no mundo, entao o rastro fica
    // pra tras. Quando a granada some/detona/para, a emissao vai a 0 (CP2.x) e o
    // efeito so e destruido depois do lifetime, pra o rastro sumir sozinho.
    // Tudo na thread do jogo: on_frame_stage (stage 7, junto do weather, sem
    // gate de local — limpa sozinho) e release (level shutdown).
    class nade_trail
    {
    public:
        void on_frame_stage( );
        void release( );

    private:
        static constexpr std::uint32_t invalid_effect_index{ static_cast<std::uint32_t>( -1 ) };
        static constexpr std::size_t k_max_trails{ 24 };
        using clock = std::chrono::steady_clock;

        struct trail_state
        {
            std::uintptr_t entity{};       // projetil seguido (0 = solto, fazendo fade)
            std::uint32_t handle{};        // handle do projetil (ponteiro reciclado != mesma granada)
            std::uint32_t effect_index{ invalid_effect_index };
            std::uintptr_t manager{};
            std::uint32_t group{};         // 0 he, 1 flash, 2 smoke, 3 molotov, 4 decoy
            int style{};
            math::vector3 last_position{};
            clock::time_point last_moved{};
            clock::time_point released_at{};
            float fade_seconds{};
            bool warmed{};                 // 1o update sai sem emissao (CP0 ainda nao estava no lugar)
            bool emitting{};

            [[nodiscard]] bool alive( ) const { return this->effect_index != invalid_effect_index; }
        };

        struct finished_entry
        {
            std::uintptr_t entity{};
            std::uint32_t handle{};
        };

        bool create_effect( trail_state& state, std::uintptr_t manager );
        bool push_controls( trail_state& state, std::uintptr_t manager, const math::vector3& position, bool emit );
        void detach( trail_state& state, std::uintptr_t manager, const char* reason );
        void destroy( trail_state& state );
        void release_all( const char* reason );
        [[nodiscard]] bool is_finished( std::uintptr_t entity, std::uint32_t handle ) const;

        std::array<trail_state, k_max_trails> m_trails{};
        // granadas que ja detonaram/pararam: nunca ganham rastro de novo
        std::vector<finished_entry> m_finished{};
        std::uint32_t m_loaded_styles{};   // bitmask: resource ja carregado neste mapa
        clock::time_point m_next_attempt{};
        unsigned m_failures{};
        bool m_faulted{};
        bool m_logged_cap{};
        float m_last_round_start_time{};
    };

    inline nade_trail g_nade_trail{};

} // namespace features::world
