#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/diag.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../world.hpp"
#include "../sky_objects.hpp"

// Sky objects: camadas de ceu (stars, shooting stars, aurora, moon, clouds,
// galaxy) feitas de particulas embutidas. Ciclo de vida copiado do weather.cpp
// (load + create guardados por SEH, falha conta e desiste depois de 3, fault
// suspende a camada ate o usuario religar ou o mapa trocar). O CP0 anda com a
// POSICAO da camera todo frame, nunca com o angulo — o ceu nao gira com a mira.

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

        // Mesma extracao do sky_dome.cpp: g_view.origin() vem (0 0 0) desde
        // 10-03, entao o olho sai da view-projection publicada (clip x=y=w=0)
        // e o far plane do plano de Gribb-Hartmann (padrao ou reversed-Z;
        // reversed-Z infinito = sem far, far_distance fica 0).
        struct matrix_camera
        {
            math::vector3 eye{};
            float far_distance{};
            bool valid{};
        };

        [[nodiscard]] matrix_camera camera_from_matrix( )
        {
            matrix_camera out{};
            if ( !systems::g_view.has_camera( ) ) return out;
            const auto m = systems::g_view.matrix( );

            const double a[ 3 ][ 3 ]{
                { m[ 0 ][ 0 ], m[ 0 ][ 1 ], m[ 0 ][ 2 ] },
                { m[ 1 ][ 0 ], m[ 1 ][ 1 ], m[ 1 ][ 2 ] },
                { m[ 3 ][ 0 ], m[ 3 ][ 1 ], m[ 3 ][ 2 ] } };
            const double rhs[ 3 ]{ -m[ 0 ][ 3 ], -m[ 1 ][ 3 ], -m[ 3 ][ 3 ] };
            const auto det3 = [ ]( const double x[ 3 ][ 3 ] )
                {
                    return x[ 0 ][ 0 ] * ( x[ 1 ][ 1 ] * x[ 2 ][ 2 ] - x[ 1 ][ 2 ] * x[ 2 ][ 1 ] )
                         - x[ 0 ][ 1 ] * ( x[ 1 ][ 0 ] * x[ 2 ][ 2 ] - x[ 1 ][ 2 ] * x[ 2 ][ 0 ] )
                         + x[ 0 ][ 2 ] * ( x[ 1 ][ 0 ] * x[ 2 ][ 1 ] - x[ 1 ][ 1 ] * x[ 2 ][ 0 ] );
                };
            const double det = det3( a );
            if ( !( std::fabs( det ) > 1e-12 ) ) return out;
            double eye[ 3 ]{};
            for ( int col = 0; col < 3; ++col )
            {
                double t[ 3 ][ 3 ]{};
                for ( int r = 0; r < 3; ++r )
                    for ( int c = 0; c < 3; ++c ) t[ r ][ c ] = c == col ? rhs[ r ] : a[ r ][ c ];
                eye[ col ] = det3( t ) / det;
            }
            out.eye = { static_cast< float >( eye[ 0 ] ), static_cast< float >( eye[ 1 ] ), static_cast< float >( eye[ 2 ] ) };
            if ( !finite( out.eye ) ) return out;
            out.valid = true;

            const double fwd_len = std::sqrt( a[ 2 ][ 0 ] * a[ 2 ][ 0 ] + a[ 2 ][ 1 ] * a[ 2 ][ 1 ] + a[ 2 ][ 2 ] * a[ 2 ][ 2 ] );
            if ( !( fwd_len > 1e-12 ) ) return out;
            const double fwd[ 3 ]{ a[ 2 ][ 0 ] / fwd_len, a[ 2 ][ 1 ] / fwd_len, a[ 2 ][ 2 ] / fwd_len };
            const auto ndc_z = [ & ]( double dist )
                {
                    double p[ 3 ]{ eye[ 0 ] + fwd[ 0 ] * dist, eye[ 1 ] + fwd[ 1 ] * dist, eye[ 2 ] + fwd[ 2 ] * dist };
                    const double z = m[ 2 ][ 0 ] * p[ 0 ] + m[ 2 ][ 1 ] * p[ 1 ] + m[ 2 ][ 2 ] * p[ 2 ] + m[ 2 ][ 3 ];
                    const double w = m[ 3 ][ 0 ] * p[ 0 ] + m[ 3 ][ 1 ] * p[ 1 ] + m[ 3 ][ 2 ] * p[ 2 ] + m[ 3 ][ 3 ];
                    return z / w;
                };
            const bool reversed = ndc_z( 1000.0 ) < ndc_z( 100.0 );
            double plane[ 4 ]{};
            for ( int c = 0; c < 4; ++c ) plane[ c ] = reversed ? m[ 2 ][ c ] : m[ 3 ][ c ] - m[ 2 ][ c ];
            const double n_len = std::sqrt( plane[ 0 ] * plane[ 0 ] + plane[ 1 ] * plane[ 1 ] + plane[ 2 ] * plane[ 2 ] );
            if ( !( n_len > 1e-9 * fwd_len ) ) return out;
            const double distance = std::fabs( plane[ 0 ] * eye[ 0 ] + plane[ 1 ] * eye[ 1 ] + plane[ 2 ] * eye[ 2 ] + plane[ 3 ] ) / n_len;
            if ( std::isfinite( distance ) && distance > 500.0 && distance < 1.0e6 )
                out.far_distance = static_cast< float >( distance );
            return out;
        }

        constexpr float k_min_radius{ 1000.0f };
        constexpr float k_max_radius{ 60000.0f };
        // Distancia automatica = 85% do far plane: o mais longe possivel sem o
        // motor recortar (domo inteiro = raio + |height| cabe). O far da view e'
        // constante por mapa (log "[sky objects] far plane", mirage 25738 u), e
        // a geometria jogavel fica bem antes dele — a camada sempre fica ATRAS do
        // mapa e o depth test esconde ela atras de qualquer parede/predio.
        constexpr float k_far_margin{ 0.85f };
        // Objeto (sprite ancorado): raio novo so recria a camada se mudar mais
        // que isso (tamanho angular vem do CP3 do spawn).
        constexpr float k_object_recreate_ratio{ 0.03f };

    } // namespace

    float sky_objects::target_radius( std::size_t index, float far_distance )
    {
        const auto& desc = world_sky::layers[ index ];
        const auto& config = settings::g_world.m_sky_objects;
        // Sem far finito (reversed-Z infinito / ilegivel): vale o slider.
        float radius = far_distance > 0.0f
            ? far_distance * k_far_margin
            : bounded( config.distance.value, world_sky::k_distance_default, world_sky::k_distance_min, world_sky::k_distance_max );
        if ( desc.type == world_sky::kind::dome && far_distance > 0.0f )
        {
            // O ponto mais longe do domo fica a ~raio + |height| do olho.
            const float height = bounded( config.layers[ index ].height.value, desc.height,
                world_sky::k_dome_height_min, world_sky::k_dome_height_max );
            radius -= std::fabs( height );
        }
        return std::clamp( radius, k_min_radius, k_max_radius );
    }

    void sky_objects::on_frame_stage( )
    {
        diag::probe_scope probe;
        const auto& config = settings::g_world.m_sky_objects;

        // Checkbox mestre (menu: "sky objects" + engrenagem) E pelo menos uma camada.
        bool any = false;
        for ( const auto& layer : config.layers ) any = any || layer.enabled.value;
        if ( k_sky_objects_retired || !config.enabled.value || !any ) { this->release( ); return; }

        // Fora de jogo / sem camera: nada vivo (tambem cobre o menu principal).
        if ( !systems::g_local.get( ).is_valid( ) || !systems::g_view.has_camera( ) )
        {
            this->release( );
            return;
        }

        const auto rules = memory::safe_read<std::uintptr_t>( addresses::globals::game_rules ).value_or( 0 );
        const auto manager = memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 );
        if ( !rules || !manager ) { this->release( ); return; }

        // O cleanup de round do motor derruba os efeitos; o handle velho nao
        // pode ir pro manager depois disso (mesma regra do weather).
        const auto round = memory::safe_read<float>( rules + SCHEMA( "C_CSGameRules", "m_fRoundStartTime"_hash ) );
        if ( !round || !std::isfinite( *round ) ) { this->release( ); return; }
        if ( *round != this->m_last_round_start_time )
        {
            this->release( );
            this->m_last_round_start_time = *round;
        }

        const auto camera = camera_from_matrix( );
        if ( !camera.valid ) return;

        if ( const float far_dist = camera.far_distance;
             std::fabs( far_dist - this->m_logged_far ) > 0.05f * std::max( far_dist, 1.0f ) )
        {
            this->m_logged_far = far_dist;
            diag::writef( diag::level::info, "[sky objects] far plane %.0f u (0 = infinite)", far_dist );
        }

        for ( std::size_t i = 0; i < this->m_layers.size( ); ++i )
        {
            auto& state = this->m_layers[ i ];
            const bool selected = config.layers[ i ].enabled.value;
            if ( state.selected != selected )
            {
                this->release_particle( state );
                state = {};
                state.selected = selected;
            }
            if ( !state.selected ) continue;
            if ( state.effect_index != invalid_effect_index && state.manager != manager )
            {
                // Nunca mandar o handle de um mapa velho pro manager novo.
                state.effect_index = invalid_effect_index;
                state.manager = 0;
                state.faulted = true;
            }
            if ( !state.faulted && state.failures < 3 )
                this->update_layer( state, i, manager, camera.eye, camera.far_distance );
        }
    }

    void sky_objects::on_render_stage( )
    {
        // So reposiciona o que o stage 7 deste frame deixou vivo; nunca cria.
        bool live = false;
        for ( const auto& state : this->m_layers )
            live = live || ( state.effect_index != invalid_effect_index && !state.faulted && state.has_offset );
        if ( !live ) return;

        diag::probe_scope probe;
        const auto manager = memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 );
        const auto rules = memory::safe_read<std::uintptr_t>( addresses::globals::game_rules ).value_or( 0 );
        if ( !manager || !rules ) return;
        // Restart de round processado dentro do FSN deste frame (entre o nosso
        // stage 7 e aqui): o motor ja derrubou os efeitos — handle velho nao vai
        // pro manager. O stage 7 do proximo frame solta e recria.
        const auto round = memory::safe_read<float>( rules + SCHEMA( "C_CSGameRules", "m_fRoundStartTime"_hash ) );
        if ( !round || *round != this->m_last_round_start_time ) return;

        const auto camera = camera_from_matrix( );
        if ( !camera.valid ) return;

        const auto set_cp = PATTERN( patterns::particle_set_control_point );
        for ( std::size_t i = 0; i < this->m_layers.size( ); ++i )
        {
            auto& state = this->m_layers[ i ];
            if ( state.effect_index == invalid_effect_index || state.faulted || !state.has_offset || state.manager != manager )
                continue;
            const math::vector3 position{ camera.eye.x + state.offset.x, camera.eye.y + state.offset.y, camera.eye.z + state.offset.z };
            if ( !finite( position ) ) continue;
            if ( !invoke_bool( set_cp, manager, state.effect_index, 0, &position, 0 ) )
            {
                diag::writef( diag::level::error, "[sky objects] render-stage CP0 rejected/faulted; layer=%s handle=%u",
                    world_sky::layers[ i ].key, state.effect_index );
                this->release_particle( state );
                state.faulted = true;
            }
        }
    }

    void sky_objects::release( )
    {
        diag::probe_scope probe;
        for ( auto& state : this->m_layers )
        {
            this->release_particle( state );
            state = {};
        }
        this->m_last_round_start_time = 0.0f;
    }

    void sky_objects::create_particle( particle_state& state, std::size_t index, std::uintptr_t manager )
    {
        const char* path = world_sky::layers[ index ].path;
        const auto now = std::chrono::steady_clock::now( );
        if ( now < state.next_attempt || state.faulted || state.failures >= 3 ) return;
        state.next_attempt = now + std::chrono::seconds( 1 );
        ++state.failures;

        const auto init = PATTERN( patterns::init_particle_path_buffer_alt );
        const auto load = PATTERN( patterns::resource_system_load );
        const auto create = PATTERN( patterns::particle_create_effect );
        if ( !init || !load || !create || !PATTERN( patterns::particle_set_control_point ) ||
             !PATTERN( patterns::particle_destroy_effect ) || !addresses::globals::resource_system )
        {
            diag::writef( diag::level::warning, "[sky objects] unavailable dependency; path=%s attempt=%u", path, state.failures );
            return;
        }

        struct buffer_string
        {
            std::uint32_t unknown1{};
            std::uint32_t unknown2{ 0xc00000c8 };
            union { std::uintptr_t pointer; std::uint8_t data[ 0xc8 ]; } storage{};
            std::uintptr_t unknown3{}, unknown4{};
        } buffer{};

        if ( !invoke( init, &buffer, path ) )
        {
            diag::writef( diag::level::error, "[sky objects] path initialization fault; path=%s", path );
            state.faulted = true;
            return;
        }
        buffer.unknown4 = 'fcpv';
        if ( !invoke( load, addresses::globals::resource_system, &buffer, "" ) )
        {
            diag::writef( diag::level::error, "[sky objects] resource load call fault; path=%s", path );
            state.faulted = true;
            return;
        }
        auto effect = invalid_effect_index;
        if ( !invoke( create, manager, &effect, path, 8, 0ll, 0ll, 0ll, 0 ) )
        {
            diag::writef( diag::level::error, "[sky objects] create fault; path=%s", path );
            state.faulted = true;
            return;
        }
        if ( effect == invalid_effect_index )
        {
            diag::writef( diag::level::warning, "[sky objects] create returned invalid handle; path=%s attempt=%u", path, state.failures );
            return;
        }
        state.effect_index = effect;
        state.manager = manager;
        diag::writef( diag::level::info, "[sky objects] create ok; layer=%s handle=%u path=%s",
            world_sky::layers[ index ].key, effect, path );
        // failures zera so depois do primeiro update de CP aceito.
    }

    void sky_objects::update_layer( particle_state& state, std::size_t index, std::uintptr_t manager,
                                    const math::vector3& eye, float far_distance )
    {
        const auto& desc = world_sky::layers[ index ];
        const auto& config = settings::g_world.m_sky_objects;
        const auto& layer = config.layers[ index ];
        const bool object = desc.type == world_sky::kind::object;

        const float wanted_radius = target_radius( index, far_distance );
        // Objeto: o tamanho angular sai do CP3 no spawn; raio novo (outro mapa /
        // far diferente / slider sem far) = recria, senao a lua mudaria de tamanho.
        if ( object && state.effect_index != invalid_effect_index && state.radius > 0.0f &&
             std::fabs( wanted_radius - state.radius ) > k_object_recreate_ratio * state.radius )
        {
            this->release_particle( state );
            state.next_attempt = {};
            state.has_offset = false;
        }

        if ( state.effect_index == invalid_effect_index )
        {
            this->create_particle( state, index, manager );
            if ( state.effect_index != invalid_effect_index ) state.radius = wanted_radius;
        }
        if ( state.effect_index == invalid_effect_index || state.faulted ) return;

        // Domo: raio acompanha o height ao vivo (so spawns novos mudam). Objeto:
        // raio fixo da instancia (posicao e tamanho com o MESMO CP3).
        const float radius = object && state.radius > 0.0f ? state.radius : wanted_radius;
        if ( !object ) state.radius = radius;

        math::vector3 offset{};
        if ( !object )
        {
            // Domo centrado no olho, deslocado na vertical.
            offset.z = bounded( layer.height.value, desc.height,
                world_sky::k_dome_height_min, world_sky::k_dome_height_max );
        }
        else
        {
            // Objeto numa DIRECAO fixa do mundo (azimute do descritor, elevacao do
            // slider "height"), a uma distancia constante do olho: como o sol,
            // nao gira com a mira e nao tem paralaxe ao andar.
            const float elevation = bounded( layer.height.value, desc.height,
                world_sky::k_object_elev_min, world_sky::k_object_elev_max ) * std::numbers::pi_v<float> / 180.0f;
            const float azimuth = desc.azimuth * std::numbers::pi_v<float> / 180.0f;
            offset.x = radius * std::cos( elevation ) * std::cos( azimuth );
            offset.y = radius * std::cos( elevation ) * std::sin( azimuth );
            offset.z = radius * std::sin( elevation );
        }
        const math::vector3 position{ eye.x + offset.x, eye.y + offset.y, eye.z + offset.z };
        if ( !finite( position ) ) return;
        state.offset = offset;
        state.has_offset = true;

        const auto color_value = layer.color.value;
        const math::vector3 color{ static_cast<float>( color_value.r ), static_cast<float>( color_value.g ), static_cast<float>( color_value.b ) };
        const math::vector3 params{
            bounded( layer.density.value, desc.density, world_sky::k_density_min, world_sky::k_density_max ),
            bounded( layer.speed.value, desc.speed, world_sky::k_speed_min, world_sky::k_speed_max ),
            0.0f };
        const math::vector3 extent{ radius, 0.0f, 0.0f };
        const math::vector3 appearance{
            bounded( layer.size.value, desc.size, world_sky::k_size_min, world_sky::k_size_max ),
            static_cast<float>( color_value.a ) / 255.0f,
            0.0f };

        const auto set_cp = PATTERN( patterns::particle_set_control_point );
        bool ok = invoke_bool( set_cp, manager, state.effect_index, 0, &position, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 1, &color, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 2, &params, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 3, &extent, 0 );
        if ( ok ) ok = invoke_bool( set_cp, manager, state.effect_index, 4, &appearance, 0 );
        if ( !ok )
        {
            diag::writef( diag::level::error, "[sky objects] control-point update rejected/faulted; layer=%s handle=%u path=%s",
                desc.key, state.effect_index, desc.path );
            this->release_particle( state );
            state.faulted = true; // volta quando a camada e religada ou no teardown do mapa
            return;
        }
        if ( state.failures != 0 )
        {
            diag::writef( diag::level::info, "[sky objects] layer live; layer=%s handle=%u radius=%.0f pos=(%.0f %.0f %.0f)",
                desc.key, state.effect_index, radius, position.x, position.y, position.z );
            state.failures = 0;
        }
    }

    void sky_objects::release_particle( particle_state& state )
    {
        const auto effect = state.effect_index;
        const auto owner = state.manager;
        // Invalida primeiro: cleanup idempotente mesmo se o motor recusar o destroy.
        state.effect_index = invalid_effect_index;
        state.manager = 0;
        if ( effect == invalid_effect_index ) return;
        const auto manager = memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 );
        if ( manager && manager == owner && !invoke( PATTERN( patterns::particle_destroy_effect ), manager, effect, true, true ) )
            state.faulted = true;
    }

} // namespace features::world
