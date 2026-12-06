#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/diag.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../player_particles.hpp"

// Player trail particles: um efeito embutido (tools/playerfx) solto nos pes do
// jogador local; as particulas ficam no mundo e formam o rastro. Ciclo de vida igual
// ao nade_trail.cpp (load + create + CPs guardados por SEH; fault desliga ate
// religar/trocar de mapa). Contrato de CPs (igual pra todo estilo e filhos): CP0 pes,
// CP1 cor RGB 0..255, CP2 (densidade, velocidade de simulacao, 0), CP3.x fade time
// do trail em segundos, CP4 (tamanho, alpha, espalhamento). A densidade vai escalada
// pela velocidade (espacamento constante no rastro); parado = 0, nada sai.

namespace features::movement {

    namespace {

        // SEH so em wrappers folha: nada de objeto C++ com unwind dentro do __try.
        template <typename... A>
        bool invoke( std::uintptr_t address, A... args )
        {
            if ( !address ) return false;
            __try { memory::call<void>( address, args... ); return true; }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
        }

        template <typename... A>
        bool invoke_bool( std::uintptr_t address, A... args )
        {
            if ( !address ) return false;
            __try { return memory::call<bool>( address, args... ); }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
        }

        [[nodiscard]] bool finite( const math::vector3& v )
        {
            return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z );
        }

        [[nodiscard]] float bounded( float value, float fallback, float low, float high )
        {
            return std::isfinite( value ) ? std::clamp( value, low, high ) : fallback;
        }

        // Ordem = STYLES de tools/playerfx/generate.py (indice persistido no config).
        constexpr const char* k_style_paths[ ]{
            "particles/embedded/player_fx_aura_v2.vpcf",
            "particles/embedded/player_fx_confetti_v2.vpcf",
            "particles/embedded/player_fx_glitter_v2.vpcf",
            "particles/embedded/player_fx_embers_v2.vpcf",
            "particles/embedded/player_fx_leaves_v2.vpcf",
            "particles/embedded/player_fx_orbs_v2.vpcf",
            "particles/embedded/player_fx_dust_v2.vpcf",
            "particles/embedded/player_fx_stars_v2.vpcf",
            "particles/embedded/player_fx_snow_v2.vpcf" };
        constexpr int k_style_count{ settings::movement::trail::k_particle_styles };
        static_assert( std::size( k_style_paths ) == k_style_count && k_style_count <= 32 ); // m_loaded_styles e bitmask de 32

        // Lifetime de todo estilo e no maximo 1x o fade time (CP3.x) + margem antes do destroy.
        constexpr float k_fade_margin{ 0.4f };
        // Densidade 1 = taxa do estilo a 250 u/s (correndo com faca); teto 1.6x (bhop).
        constexpr float k_reference_speed{ 250.0f };
        constexpr float k_max_speed_scale{ 1.6f };
        // Abaixo disso conta como parado: o rastro nao empilha particula no lugar.
        constexpr float k_moving_speed{ 15.0f };

        [[nodiscard]] std::optional<math::vector3> pawn_position( std::uintptr_t pawn )
        {
            const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
            if ( !node ) return std::nullopt;
            const auto origin = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
            if ( !origin || !finite( *origin ) || origin->length_sqr( ) < 1.0f ) return std::nullopt;
            return origin;
        }

        // Mesmo arco-iris da linha (player_trail.cpp hsv, saturacao .65).
        [[nodiscard]] math::vector3 rainbow( float hue )
        {
            hue -= std::floor( hue );
            constexpr float saturation{ 0.65f };
            const auto channel = [ & ]( float x ) { return ( 1.0f - saturation + std::clamp( x, 0.0f, 1.0f ) * saturation ) * 255.0f; };
            return { channel( std::fabs( hue * 6.0f - 3.0f ) - 1.0f ),
                     channel( 2.0f - std::fabs( hue * 6.0f - 2.0f ) ),
                     channel( 2.0f - std::fabs( hue * 6.0f - 4.0f ) ) };
        }
    }

    void player_particles::on_frame_stage( )
    {
        diag::probe_scope probe;
        const auto& cfg = settings::g_movement.m_trail;
        const bool any_alive = m_active.alive( ) || m_fading.alive( );

        if ( !cfg.enabled.value || !cfg.drops_particles( ) )
        {
            if ( any_alive ) release_all( "disabled" );
            m_faulted = false; // religar tenta de novo
            m_failures = 0;
            return;
        }

        const auto local = systems::g_local.get( );
        if ( !local.is_valid( ) || !systems::g_view.has_camera( ) )
        {
            if ( any_alive ) release_all( "no local/camera" );
            return;
        }

        const auto manager = memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 );
        if ( !manager )
        {
            if ( any_alive ) release_all( "no manager" );
            return;
        }

        // Handle de outro manager (troca de mapa) nunca vai pro manager novo.
        if ( m_active.alive( ) && m_active.manager != manager ) m_active = {};
        if ( m_fading.alive( ) && m_fading.manager != manager ) m_fading = {};

        const auto now = clock::now( );
        if ( m_fading.alive( ) && std::chrono::duration<float>( now - m_fading.released_at ).count( ) >= m_fading.fade_seconds )
            destroy( m_fading );

        if ( m_faulted ) return;

        const auto position = local.is_alive && local.pawn ? pawn_position( local.pawn ) : std::nullopt;
        if ( !position )
        {
            // morto / espectando: para de emitir, as vivas somem sozinhas
            if ( m_active.alive( ) ) detach( manager, "dead" );
            m_last_sample = {};
            return;
        }

        // velocidade pela distancia andada entre frames (suavizada; teleporte/respawn zera)
        if ( m_last_sample != clock::time_point{} )
        {
            const float dt = std::chrono::duration<float>( now - m_last_sample ).count( );
            if ( dt > 0.0f )
            {
                const float moved = ( *position - m_last_position ).length( );
                const float sample = moved > 256.0f ? 0.0f : moved / dt;
                m_speed += ( sample - m_speed ) * std::min( dt * 10.0f, 1.0f );
            }
        }
        m_last_position = *position;
        m_last_sample = now;

        const int style = std::clamp( cfg.particle_style.value, 0, k_style_count - 1 );
        if ( m_active.alive( ) && m_active.style != style ) detach( manager, "style changed" );

        if ( !m_active.alive( ) )
        {
            if ( now < m_next_attempt ) return;
            effect_state fresh{};
            fresh.style = style;
            if ( !create_effect( fresh, manager ) ) return;
            m_active = fresh;
            // CP0 ja no lugar antes da primeira simulacao; emissao so a partir do 2o update.
            if ( push_controls( m_active, manager, *position, 0.0f ) )
                diag::writef( diag::level::debug, "[player particles] create ok; style=%d handle=%u", style, m_active.effect_index );
            return;
        }

        const float emission = m_active.warmed && m_speed > k_moving_speed
            ? std::min( m_speed / k_reference_speed, k_max_speed_scale ) : 0.0f;
        m_active.warmed = true;
        push_controls( m_active, manager, *position, emission );
    }

    void player_particles::release( )
    {
        diag::probe_scope probe;
        release_all( "level shutdown" );
        m_loaded_styles = 0; // resource morre com o mapa
        m_failures = 0;
        m_faulted = false;
        m_next_attempt = {};
        m_last_sample = {};
        m_speed = 0.0f;
    }

    bool player_particles::create_effect( effect_state& state, std::uintptr_t manager )
    {
        const char* path = k_style_paths[ std::clamp( state.style, 0, k_style_count - 1 ) ];

        const auto init = PATTERN( patterns::init_particle_path_buffer_alt );
        const auto load = PATTERN( patterns::resource_system_load );
        const auto create = PATTERN( patterns::particle_create_effect );
        if ( !init || !load || !create || !PATTERN( patterns::particle_set_control_point ) ||
             !PATTERN( patterns::particle_destroy_effect ) || !addresses::globals::resource_system )
        {
            diag::writef( diag::level::error, "[player particles] unavailable dependency; feature suspended path=%s", path );
            m_faulted = true;
            return false;
        }

        const auto bit = 1u << state.style;
        if ( !( m_loaded_styles & bit ) )
        {
            struct buffer_string
            {
                std::uint32_t unknown1{};
                std::uint32_t unknown2{ 0xc00000c8 };
                union { std::uintptr_t pointer; std::uint8_t data[ 0xc8 ]; } storage{};
                std::uintptr_t unknown3{}, unknown4{};
            } buffer{};

            if ( !invoke( init, &buffer, path ) )
            {
                diag::writef( diag::level::error, "[player particles] path initialization fault; path=%s", path );
                m_faulted = true;
                return false;
            }
            buffer.unknown4 = 'fcpv';
            if ( !invoke( load, addresses::globals::resource_system, &buffer, "" ) )
            {
                diag::writef( diag::level::error, "[player particles] resource load call fault; path=%s", path );
                m_faulted = true;
                return false;
            }
            m_loaded_styles |= bit;
            diag::writef( diag::level::info, "[player particles] resource loaded; path=%s", path );
        }

        auto effect = invalid_effect_index;
        if ( !invoke( create, manager, &effect, path, 8, 0ll, 0ll, 0ll, 0 ) )
        {
            diag::writef( diag::level::error, "[player particles] create fault; feature suspended path=%s", path );
            m_faulted = true;
            return false;
        }
        if ( effect == invalid_effect_index )
        {
            ++m_failures;
            diag::writef( diag::level::warning, "[player particles] create returned invalid handle; path=%s attempt=%u", path, m_failures );
            if ( m_failures >= 3 )
            {
                // backoff: nao martela o create todo frame
                m_next_attempt = clock::now( ) + std::chrono::seconds( 2 );
                m_failures = 0;
            }
            return false;
        }

        m_failures = 0;
        state.effect_index = effect;
        state.manager = manager;
        return true;
    }

    bool player_particles::push_controls( effect_state& state, std::uintptr_t manager, const math::vector3& position, float emission )
    {
        const auto& cfg = settings::g_movement.m_trail;
        const auto& base = cfg.color.value;
        // double: steady_clock desde o boot em float perde precisao depois de alguns dias
        const double seconds = std::chrono::duration<double>( clock::now( ).time_since_epoch( ) ).count( );
        const math::vector3 color = cfg.rainbow.value
            ? rainbow( static_cast<float>( std::fmod( seconds * 0.25 * bounded( cfg.rainbow_speed.value, 1.0f, 0.1f, 5.0f ), 1.0 ) ) )
            : math::vector3{ static_cast<float>( base.r ), static_cast<float>( base.g ), static_cast<float>( base.b ) };
        const float lifetime = bounded( cfg.lifetime.value, 1.5f, 0.2f, 6.0f );
        // CP2.y = velocidade de simulacao: SEMPRE 1 (0 congela o efeito).
        const math::vector3 params{ emission * bounded( cfg.particle_density.value, 1.0f, 0.25f, 4.0f ), 1.0f, 0.0f };
        const math::vector3 life{ lifetime, 0.0f, 0.0f };
        const math::vector3 appearance{ bounded( cfg.particle_size.value, 1.0f, 0.25f, 3.0f ), static_cast<float>( base.a ) / 255.0f,
                                        bounded( cfg.particle_spread.value, 1.0f, 0.25f, 3.0f ) };

        const auto set_cp = PATTERN( patterns::particle_set_control_point );
        bool ok = invoke_bool( set_cp, manager, state.effect_index, 0, &position, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 1, &color, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 2, &params, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 3, &life, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 4, &appearance, 0 );
        if ( !ok )
        {
            diag::writef( diag::level::error, "[player particles] control-point update rejected/faulted; handle=%u style=%d",
                state.effect_index, state.style );
            destroy( state );
            return false;
        }
        state.fade_seconds = lifetime + k_fade_margin;
        return true;
    }

    void player_particles::detach( std::uintptr_t manager, const char* reason )
    {
        // So para a emissao (CP2.x = 0): as particulas vivas terminam o lifetime no
        // mundo. So cabe um efeito sumindo: o anterior, se ainda existir, sai na hora.
        if ( m_fading.alive( ) ) destroy( m_fading );
        const math::vector3 params{ 0.0f, 1.0f, 0.0f };
        if ( !invoke_bool( PATTERN( patterns::particle_set_control_point ), manager, m_active.effect_index, 2, &params, 0 ) )
        {
            diag::writef( diag::level::warning, "[player particles] stop emission rejected; destroying handle=%u reason=%s", m_active.effect_index, reason );
            destroy( m_active );
            return;
        }
        diag::writef( diag::level::debug, "[player particles] detach; handle=%u style=%d reason=%s fade=%.2fs",
            m_active.effect_index, m_active.style, reason, m_active.fade_seconds );
        m_fading = m_active;
        m_fading.released_at = clock::now( );
        if ( m_fading.fade_seconds <= 0.0f ) m_fading.fade_seconds = 6.0f + k_fade_margin;
        m_active = {};
    }

    void player_particles::destroy( effect_state& state )
    {
        const auto effect = state.effect_index;
        const auto owner = state.manager;
        // Invalida primeiro: cleanup idempotente mesmo se o motor recusar o destroy.
        state = {};
        if ( effect == invalid_effect_index ) return;
        const auto manager = memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 );
        if ( manager && manager == owner && !invoke( PATTERN( patterns::particle_destroy_effect ), manager, effect, true, true ) )
        {
            diag::writef( diag::level::error, "[player particles] destroy fault; handle=%u (feature suspended)", effect );
            m_faulted = true;
        }
    }

    void player_particles::release_all( const char* reason )
    {
        const unsigned released = ( m_active.alive( ) ? 1u : 0u ) + ( m_fading.alive( ) ? 1u : 0u );
        destroy( m_active );
        destroy( m_fading );
        if ( released )
            diag::writef( diag::level::info, "[player particles] released %u effect(s); reason=%s", released, reason );
    }

} // namespace features::movement
