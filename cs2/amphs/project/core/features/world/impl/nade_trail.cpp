#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/diag.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../nade_trail.hpp"

// Grenade trail: um efeito embutido (tools/nadefx) por granada em voo. Ciclo de
// vida copiado do weather.cpp/sky_objects.cpp (load + create + CPs guardados por
// SEH; fault desliga ate religar/trocar de mapa). Contrato de CPs (igual pra todo
// estilo e filhos): CP0 posicao, CP1 cor RGB 0..255, CP2 (densidade, velocidade
// de simulacao, 0), CP3.x lifetime em s, CP4 (tamanho, alpha, 0). Densidade 0 =
// para de emitir: as particulas vivas terminam o lifetime e o rastro some sozinho.

namespace features::world {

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

        // Ordem = STYLES de tools/nadefx/generate.py (indice persistido no config).
        constexpr const char* k_style_paths[ ]{
            "particles/embedded/nade_trail_glow_v1.vpcf",
            "particles/embedded/nade_trail_smoke_v1.vpcf",
            "particles/embedded/nade_trail_sparks_v1.vpcf",
            "particles/embedded/nade_trail_comet_v1.vpcf",
            // through walls: mesma ordem, indice + k_style_count
            "particles/embedded/nade_trail_glow_v1_xray.vpcf",
            "particles/embedded/nade_trail_smoke_v1_xray.vpcf",
            "particles/embedded/nade_trail_sparks_v1_xray.vpcf",
            "particles/embedded/nade_trail_comet_v1_xray.vpcf" };
        constexpr int k_style_count{ settings::esp::projectile::trail::k_style_count };
        constexpr int k_path_count{ static_cast<int>( std::size( k_style_paths ) ) };
        static_assert( k_path_count == k_style_count * 2 && k_path_count <= 32 ); // m_loaded_styles e bitmask de 32

        constexpr const char* k_group_names[ ]{ "he", "flash", "smoke", "molotov", "decoy" };

        // Parado por mais que isso: sem emissao (nao empilha particula no chao).
        constexpr float k_rest_seconds{ 0.15f };
        // Parado por mais que isso: rastro solto e granada marcada como encerrada.
        constexpr float k_rest_finish_seconds{ 2.5f };
        // Movimento minimo (unidades) que conta como "andou".
        constexpr float k_move_epsilon{ 1.5f };
        // Margem depois do lifetime antes do destroy (filhos: faisca vive ate 0.6 s).
        constexpr float k_fade_margin{ 0.35f };

        [[nodiscard]] std::uint32_t projectile_group( std::uint32_t schema_hash )
        {
            switch ( schema_hash )
            {
            case "C_HEGrenadeProjectile"_hash:    return 0;
            case "C_FlashbangProjectile"_hash:    return 1;
            case "C_SmokeGrenadeProjectile"_hash: return 2;
            case "C_MolotovProjectile"_hash:      return 3;
            case "C_DecoyProjectile"_hash:        return 4;
            default:                              return UINT32_MAX;
            }
        }

        // Granada que ja virou efeito (explodiu / soltou fumaca / decoy atirando).
        // Molotov some da lista ao virar C_Inferno, nao precisa de campo.
        [[nodiscard]] bool detonated( std::uintptr_t entity, std::uint32_t group )
        {
            int offset = 0;
            switch ( group )
            {
            case 0:
            case 1: offset = SCHEMA( "C_BaseCSGrenadeProjectile", "m_nExplodeEffectTickBegin"_hash ); break;
            case 2: offset = SCHEMA( "C_SmokeGrenadeProjectile", "m_nSmokeEffectTickBegin"_hash ); break;
            case 4: offset = SCHEMA( "C_DecoyProjectile", "m_nDecoyShotTick"_hash ); break;
            default: return false;
            }
            return offset > 0 && memory::safe_read<std::int32_t>( entity + offset ).value_or( 0 ) > 0;
        }

        [[nodiscard]] std::optional<math::vector3> projectile_position( std::uintptr_t entity )
        {
            const auto node = memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
            if ( !node ) return std::nullopt;
            const auto origin = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
            if ( !origin || !finite( *origin ) || origin->length_sqr( ) < 1.0f ) return std::nullopt;
            return origin;
        }

        // hide own / hide teammates / hide enemies (zero = todas as granadas).
        [[nodiscard]] bool hidden_by_owner( std::uintptr_t entity, const systems::local::snapshot& local,
                                            std::uint32_t local_pawn_handle, const settings::esp::projectile::trail& cfg )
        {
            if ( !cfg.hide_own.value && !cfg.hide_teammates.value && !cfg.hide_enemies.value ) return false;
            const auto thrower = memory::safe_read<std::uint32_t>( entity + SCHEMA( "C_BaseGrenade", "m_hThrower"_hash ) ).value_or( 0xffffffffu );
            const bool valid = thrower != 0 && thrower != 0xffffffffu;
            if ( valid && local_pawn_handle && thrower == local_pawn_handle ) return cfg.hide_own.value;
            bool enemy = true; // dono desconhecido conta como inimigo (igual ao projectile trajectory)
            if ( valid )
            {
                if ( const auto pawn = systems::g_entities.lookup( thrower ) )
                {
                    if ( const auto team = memory::safe_read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ) )
                        enemy = local.is_this_other_team( *team );
                }
            }
            return enemy ? cfg.hide_enemies.value : cfg.hide_teammates.value;
        }
    }

    void nade_trail::on_frame_stage( )
    {
        diag::probe_scope probe;
        const auto& cfg = settings::g_esp.m_projectile.m_trail;
        const bool any_alive = std::any_of( m_trails.begin( ), m_trails.end( ), []( const trail_state& s ) { return s.alive( ); } );

        if ( !cfg.enabled.value )
        {
            if ( any_alive ) release_all( "disabled" );
            m_finished.clear( );
            m_faulted = false; // religar tenta de novo
            m_failures = 0;
            return;
        }

        const auto local = systems::g_local.get( );
        if ( !local.is_valid( ) || !systems::g_view.has_camera( ) )
        {
            if ( any_alive ) release_all( "no local/camera" );
            m_finished.clear( );
            return;
        }

        const auto manager = memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 );
        const auto rules = memory::safe_read<std::uintptr_t>( addresses::globals::game_rules ).value_or( 0 );
        if ( !manager || !rules )
        {
            if ( any_alive ) release_all( "no manager/rules" );
            return;
        }

        const auto round = memory::safe_read<float>( rules + SCHEMA( "C_CSGameRules", "m_fRoundStartTime"_hash ) );
        if ( round && std::isfinite( *round ) && *round != m_last_round_start_time )
        {
            if ( any_alive ) release_all( "round start" );
            m_finished.clear( );
            m_last_round_start_time = *round;
        }

        // Handle de outro manager (troca de mapa) nunca vai pro manager novo.
        for ( auto& state : m_trails )
        {
            if ( state.alive( ) && state.manager != manager )
                state = {};
        }

        if ( m_faulted ) return;

        // estado guarda o indice do path: trocar through walls tambem recria o efeito
        const int style = std::clamp( cfg.style.value, 0, k_style_count - 1 ) + ( cfg.through_walls.value ? k_style_count : 0 );
        const auto now = clock::now( );
        const auto projectiles = systems::g_entities.get_by_type( systems::entities::type::projectile );
        const auto local_pawn_handle = local.controller
            ? memory::safe_read<std::uint32_t>( local.controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 )
            : 0u;

        const auto find_entry = [ & ]( std::uintptr_t entity, std::uint32_t handle ) -> const systems::entities::cached*
        {
            for ( const auto& entry : projectiles )
                if ( entry.ptr == entity && ( !handle || !entry.handle_known || entry.handle == handle ) )
                    return &entry;
            return nullptr;
        };
        const auto mark_finished = [ & ]( std::uintptr_t entity, std::uint32_t handle )
        {
            if ( !is_finished( entity, handle ) ) m_finished.push_back( { entity, handle } );
        };

        // 1) rastros presos a uma granada: segue, para de emitir ou solta.
        for ( auto& state : m_trails )
        {
            if ( !state.alive( ) || !state.entity ) continue;

            const auto* entry = find_entry( state.entity, state.handle );
            if ( !entry ) { detach( state, manager, "removed" ); continue; }
            if ( state.style != style ) { detach( state, manager, "style changed" ); continue; }
            if ( detonated( state.entity, state.group ) )
            {
                mark_finished( state.entity, state.handle );
                detach( state, manager, "detonated" );
                continue;
            }
            if ( hidden_by_owner( state.entity, local, local_pawn_handle, cfg ) ) { detach( state, manager, "filtered" ); continue; }

            const auto position = projectile_position( state.entity );
            if ( !position ) { detach( state, manager, "no position" ); continue; }

            if ( ( *position - state.last_position ).length_sqr( ) > k_move_epsilon * k_move_epsilon )
            {
                state.last_position = *position;
                state.last_moved = now;
            }
            const float resting = std::chrono::duration<float>( now - state.last_moved ).count( );
            if ( resting > k_rest_finish_seconds )
            {
                mark_finished( state.entity, state.handle );
                detach( state, manager, "resting" );
                continue;
            }

            const bool emit = state.warmed && resting < k_rest_seconds;
            state.warmed = true;
            if ( push_controls( state, manager, *position, emit ) ) state.emitting = emit;
        }

        // 2) granadas novas ganham um rastro (teto k_max_trails simultaneos).
        for ( const auto& entry : projectiles )
        {
            if ( !entry.ptr ) continue;
            const auto group = projectile_group( entry.schema_hash );
            if ( group == UINT32_MAX ) continue; // C_Inferno etc.
            const auto handle = entry.handle_known ? entry.handle : 0u;
            if ( is_finished( entry.ptr, handle ) ) continue;

            const bool tracked = std::any_of( m_trails.begin( ), m_trails.end( ), [ & ]( const trail_state& s )
            {
                return s.alive( ) && s.entity == entry.ptr && ( !s.handle || !handle || s.handle == handle );
            } );
            if ( tracked ) continue;

            if ( detonated( entry.ptr, group ) ) { mark_finished( entry.ptr, handle ); continue; }
            if ( hidden_by_owner( entry.ptr, local, local_pawn_handle, cfg ) ) continue;
            const auto position = projectile_position( entry.ptr );
            if ( !position ) continue;

            if ( now < m_next_attempt ) break;
            auto slot = std::find_if( m_trails.begin( ), m_trails.end( ), []( const trail_state& s ) { return !s.alive( ); } );
            if ( slot == m_trails.end( ) )
            {
                if ( !m_logged_cap )
                {
                    diag::writef( diag::level::warning, "[nade trail] cap of %zu simultaneous trails reached; new grenades skipped", k_max_trails );
                    m_logged_cap = true;
                }
                break;
            }

            trail_state fresh{};
            fresh.entity = entry.ptr;
            fresh.handle = handle;
            fresh.group = group;
            fresh.style = style;
            fresh.last_position = *position;
            fresh.last_moved = now;
            if ( !create_effect( fresh, manager ) )
            {
                if ( m_faulted ) return;
                break; // tenta de novo no proximo frame / depois do backoff
            }
            *slot = fresh;
            // CP0 ja no lugar antes da primeira simulacao; emissao so a partir do 2o update.
            if ( push_controls( *slot, manager, *position, false ) )
                diag::writef( diag::level::debug, "[nade trail] create ok; type=%s style=%d handle=%u pos=(%.0f %.0f %.0f)",
                    k_group_names[ group ], style, slot->effect_index, position->x, position->y, position->z );
        }

        // 3) rastros soltos: destroy depois do lifetime (as particulas ja sumiram).
        for ( auto& state : m_trails )
        {
            if ( !state.alive( ) || state.entity ) continue;
            if ( std::chrono::duration<float>( now - state.released_at ).count( ) >= state.fade_seconds )
                destroy( state );
        }
        if ( m_logged_cap && std::none_of( m_trails.begin( ), m_trails.end( ), []( const trail_state& s ) { return s.alive( ); } ) )
            m_logged_cap = false;

        // 4) esquece granadas encerradas que nao existem mais (ponteiro pode ser reciclado).
        std::erase_if( m_finished, [ & ]( const finished_entry& f ) { return !find_entry( f.entity, f.handle ); } );
    }

    void nade_trail::release( )
    {
        diag::probe_scope probe;
        release_all( "level shutdown" );
        m_finished.clear( );
        m_loaded_styles = 0; // resource morre com o mapa
        m_failures = 0;
        m_faulted = false;
        m_logged_cap = false;
        m_next_attempt = {};
        m_last_round_start_time = 0.0f;
    }

    bool nade_trail::create_effect( trail_state& state, std::uintptr_t manager )
    {
        const int style = std::clamp( state.style, 0, k_path_count - 1 );
        const char* path = k_style_paths[ style ];

        const auto init = PATTERN( patterns::init_particle_path_buffer_alt );
        const auto load = PATTERN( patterns::resource_system_load );
        const auto create = PATTERN( patterns::particle_create_effect );
        if ( !init || !load || !create || !PATTERN( patterns::particle_set_control_point ) ||
             !PATTERN( patterns::particle_destroy_effect ) || !addresses::globals::resource_system )
        {
            diag::writef( diag::level::error, "[nade trail] unavailable dependency; feature suspended path=%s", path );
            m_faulted = true;
            return false;
        }

        const auto bit = 1u << style;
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
                diag::writef( diag::level::error, "[nade trail] path initialization fault; path=%s", path );
                m_faulted = true;
                return false;
            }
            buffer.unknown4 = 'fcpv';
            if ( !invoke( load, addresses::globals::resource_system, &buffer, "" ) )
            {
                diag::writef( diag::level::error, "[nade trail] resource load call fault; path=%s", path );
                m_faulted = true;
                return false;
            }
            m_loaded_styles |= bit;
            diag::writef( diag::level::info, "[nade trail] resource loaded; path=%s", path );
        }

        auto effect = invalid_effect_index;
        if ( !invoke( create, manager, &effect, path, 8, 0ll, 0ll, 0ll, 0 ) )
        {
            diag::writef( diag::level::error, "[nade trail] create fault; feature suspended path=%s", path );
            m_faulted = true;
            return false;
        }
        if ( effect == invalid_effect_index )
        {
            ++m_failures;
            diag::writef( diag::level::warning, "[nade trail] create returned invalid handle; path=%s attempt=%u", path, m_failures );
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

    bool nade_trail::push_controls( trail_state& state, std::uintptr_t manager, const math::vector3& position, bool emit )
    {
        const auto& cfg = settings::g_esp.m_projectile.m_trail;
        const auto color_value = cfg.color( state.group ).value;
        const math::vector3 color{ static_cast<float>( color_value.r ), static_cast<float>( color_value.g ), static_cast<float>( color_value.b ) };
        // CP2.y = velocidade de simulacao: SEMPRE 1 (0 congela o efeito).
        const math::vector3 params{ emit ? 1.0f : 0.0f, 1.0f, 0.0f };
        const math::vector3 life{ bounded( cfg.lifetime.value, 1.2f, 0.2f, 4.0f ), 0.0f, 0.0f };
        const math::vector3 appearance{ bounded( cfg.width.value, 1.0f, 0.25f, 3.0f ), static_cast<float>( color_value.a ) / 255.0f, 0.0f };

        const auto set_cp = PATTERN( patterns::particle_set_control_point );
        bool ok = invoke_bool( set_cp, manager, state.effect_index, 0, &position, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 1, &color, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 2, &params, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 3, &life, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 4, &appearance, 0 );
        if ( !ok )
        {
            diag::writef( diag::level::error, "[nade trail] control-point update rejected/faulted; handle=%u type=%s",
                state.effect_index, k_group_names[ std::min<std::uint32_t>( state.group, 4 ) ] );
            destroy( state );
            return false;
        }
        state.fade_seconds = std::max( life.x, 0.6f ) + k_fade_margin;
        return true;
    }

    void nade_trail::detach( trail_state& state, std::uintptr_t manager, const char* reason )
    {
        // So para a emissao (CP2.x = 0): o rastro que ja existe termina o lifetime
        // no mundo. CP0 fica onde a granada foi vista por ultimo.
        const math::vector3 params{ 0.0f, 1.0f, 0.0f };
        if ( !invoke_bool( PATTERN( patterns::particle_set_control_point ), manager, state.effect_index, 2, &params, 0 ) )
        {
            diag::writef( diag::level::warning, "[nade trail] stop emission rejected; destroying handle=%u reason=%s", state.effect_index, reason );
            destroy( state );
            return;
        }
        diag::writef( diag::level::debug, "[nade trail] detach; handle=%u type=%s reason=%s fade=%.2fs",
            state.effect_index, k_group_names[ std::min<std::uint32_t>( state.group, 4 ) ], reason, state.fade_seconds );
        state.entity = 0;
        state.handle = 0;
        state.emitting = false;
        state.released_at = clock::now( );
        if ( state.fade_seconds <= 0.0f ) state.fade_seconds = 0.6f + k_fade_margin;
    }

    void nade_trail::destroy( trail_state& state )
    {
        const auto effect = state.effect_index;
        const auto owner = state.manager;
        // Invalida primeiro: cleanup idempotente mesmo se o motor recusar o destroy.
        state = {};
        if ( effect == invalid_effect_index ) return;
        const auto manager = memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 );
        if ( manager && manager == owner && !invoke( PATTERN( patterns::particle_destroy_effect ), manager, effect, true, true ) )
        {
            diag::writef( diag::level::error, "[nade trail] destroy fault; handle=%u (feature suspended)", effect );
            m_faulted = true;
        }
    }

    void nade_trail::release_all( const char* reason )
    {
        unsigned released = 0;
        for ( auto& state : m_trails )
        {
            if ( state.alive( ) ) ++released;
            destroy( state );
        }
        if ( released )
            diag::writef( diag::level::info, "[nade trail] released %u effect(s); reason=%s", released, reason );
    }

    bool nade_trail::is_finished( std::uintptr_t entity, std::uint32_t handle ) const
    {
        return std::any_of( m_finished.begin( ), m_finished.end( ), [ & ]( const finished_entry& f )
        {
            return f.entity == entity && ( !f.handle || !handle || f.handle == handle );
        } );
    }

} // namespace features::world
