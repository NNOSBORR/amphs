#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/diag.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/misc/client_props.hpp>
#include <protection/game_addresses.hpp>
#include "../world.hpp"

namespace features::world {

    namespace client_props = features::misc::client_props;

    namespace {

        // Raio assumido se os bounds do prop nao forem legiveis. So afeta o
        // tamanho real do domo — o log mostra quando isso acontece.
        constexpr float k_fallback_radius{ 1024.0f };

        [[nodiscard]] bool finite( const math::vector3& v )
        {
            return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z );
        }

        // Camera tirada SO da view-projection publicada no stage 12 (a mesma
        // que vai pra tela). Antes o olho vinha de g_view.origin() (render_view,
        // que tambem roda pra outras views) e a direcao dos angulos: misturar
        // as duas fontes dava um far plane que mudava com a mira (500..270k no
        // log) e o domo encolhia/deslocava pro lado ao virar o mouse.
        struct matrix_camera
        {
            math::vector3 eye{};
            float far_distance{}; // 0 = sem far finito (reversed-Z infinito) ou ilegivel
            bool valid{};
        };

        [[nodiscard]] matrix_camera camera_from_matrix( )
        {
            matrix_camera out{};
            if ( !systems::g_view.has_camera( ) ) return out;
            const auto m = systems::g_view.matrix( );

            // Olho = ponto onde clip x = y = w = 0 (linhas 0, 1 e 3). Cramer.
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

            // Far plane (Gribb-Hartmann). Padrao: w - z = 0; reversed-Z: z = 0.
            // Qual dos dois: z/w cresce com a distancia no padrao e cai no reversed.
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
            // Reversed-Z infinito: linha z = (0,0,0,near) -> sem far, nao encolhe.
            if ( !( n_len > 1e-9 * fwd_len ) ) return out;
            const double distance = std::fabs( plane[ 0 ] * eye[ 0 ] + plane[ 1 ] * eye[ 1 ] + plane[ 2 ] * eye[ 2 ] + plane[ 3 ] ) / n_len;
            if ( std::isfinite( distance ) && distance > 500.0 && distance < 1.0e6 )
                out.far_distance = static_cast< float >( distance );
            return out;
        }

    } // namespace

    void sky_dome::remove( )
    {
        this->m_entity.store( 0, std::memory_order_release );
        if ( this->m_handle != client_props::invalid_handle )
        {
            client_props::remove( this->m_handle );
        }
        this->m_handle = client_props::invalid_handle;
        this->m_native_radius = 0.0f;
        this->m_applied_scale = 0.0f;
    }

    void sky_dome::on_level_shutdown( )
    {
        // O prop esta no spawn group do mapa: morre junto, so esquecer.
        this->m_entity.store( 0, std::memory_order_release );
        this->m_handle = client_props::invalid_handle;
        this->m_native_radius = 0.0f;
        this->m_applied_scale = 0.0f;
        this->m_failures = 0;
        this->m_next_attempt = {};
    }

    void sky_dome::on_frame_stage( )
    {
        const auto& cfg = settings::g_world.m_scene.skybox;
        const auto local = systems::g_local.get( );
        if ( !cfg.sky_chams.value || !local.pawn || !systems::g_view.has_camera( ) )
        {
            if ( this->m_handle != client_props::invalid_handle ) this->remove( );
            return;
        }

        const auto set_origin = PATTERN( patterns::entity_set_abs_origin );
        const auto set_scale = PATTERN( patterns::entity_set_abs_scale );
        if ( !set_origin || !set_scale ) return;

        auto entity = this->m_handle != client_props::invalid_handle ? client_props::resolve( this->m_handle ) : 0;
        if ( !entity )
        {
            // Nunca criado, ou sumiu (cleanup de round/mapa): recria com backoff.
            this->m_entity.store( 0, std::memory_order_release );
            this->m_handle = client_props::invalid_handle;
            const auto now = std::chrono::steady_clock::now( );
            if ( now < this->m_next_attempt ) return;

            this->m_handle = client_props::spawn_world( local.pawn, k_model );
            entity = this->m_handle != client_props::invalid_handle ? client_props::resolve( this->m_handle ) : 0;
            if ( !entity )
            {
                this->m_handle = client_props::invalid_handle;
                ++this->m_failures;
                this->m_next_attempt = now + std::chrono::seconds( std::min( 30u, 1u << std::min( this->m_failures, 5u ) ) );
                if ( this->m_failures <= 3 )
                    diag::writef( diag::level::warning, "[sky chams] dome spawn failed (attempt %u)", this->m_failures );
                return;
            }
            this->m_failures = 0;
            this->m_native_radius = 0.0f;
            this->m_applied_scale = 0.0f;
            diag::writef( diag::level::info, "[sky chams] dome spawned entity=%llx", static_cast< unsigned long long >( entity ) );
        }

        // Bounds em escala 1 (lidos antes da primeira escala). Decide raio e se
        // o modelo e' hemisferio (base na altura 0) ou esfera (centro no meio).
        if ( this->m_native_radius <= 0.0f )
        {
            const auto collision = entity + SCHEMA( "C_BaseModelEntity", "m_Collision"_hash );
            const auto mins = memory::safe_read<math::vector3>( collision + SCHEMA( "CCollisionProperty", "m_vecMins"_hash ) );
            const auto maxs = memory::safe_read<math::vector3>( collision + SCHEMA( "CCollisionProperty", "m_vecMaxs"_hash ) );
            float radius{};
            if ( mins && maxs && finite( *mins ) && finite( *maxs ) )
            {
                radius = std::max( { std::fabs( mins->x ), std::fabs( mins->y ), std::fabs( maxs->x ), std::fabs( maxs->y ) } );
                this->m_native_min_z = mins->z;
                this->m_native_max_z = maxs->z;
                this->m_native_center_z = 0.5f * ( mins->z + maxs->z );
                diag::writef( diag::level::info, "[sky chams] dome bounds mins=(%.0f %.0f %.0f) maxs=(%.0f %.0f %.0f)",
                    mins->x, mins->y, mins->z, maxs->x, maxs->y, maxs->z );
            }
            if ( !( radius > 1.0f ) || radius > 1.0e6f )
            {
                diag::writef( diag::level::warning, "[sky chams] dome bounds unreadable, assuming radius %.0f", k_fallback_radius );
                radius = k_fallback_radius;
                this->m_native_min_z = 0.0f;
                this->m_native_max_z = k_fallback_radius;
                this->m_native_center_z = 0.0f;
            }
            this->m_native_radius = radius;
        }

        const bool hemisphere = this->m_native_min_z > -0.25f * this->m_native_radius;
        const float height_offset = std::isfinite( cfg.sky_chams_height.value )
            ? std::clamp( cfg.sky_chams_height.value, -10000.0f, 10000.0f ) : 0.0f;
        const float native_height = std::max( this->m_native_max_z - this->m_native_min_z, 1.0f );

        // Ponto do domo mais longe do olho pra um dado raio: o topo (o skydome
        // do nuke e' mais alto que largo, 2630 x 2048) ou a borda da base.
        const auto farthest = [ & ]( float radius_units )
            {
                const float scale_for = radius_units / this->m_native_radius;
                if ( !hemisphere )
                    return std::max( radius_units, 0.5f * native_height * scale_for ) + std::fabs( height_offset );
                const float eye_above_base = 0.15f * radius_units - height_offset;
                return std::max( std::sqrt( radius_units * radius_units + eye_above_base * eye_above_base ),
                                 native_height * scale_for - eye_above_base );
            };

        auto size = std::isfinite( cfg.sky_chams_size.value ) ? std::clamp( cfg.sky_chams_size.value, 1000.0f, 30000.0f ) : 8000.0f;
        const float wanted = size;
        const auto camera = camera_from_matrix( );
        if ( !camera.valid ) return;
        if ( const float far_dist = camera.far_distance; far_dist > 0.0f )
        {
            // Encolhe ate o ponto mais longe caber com 8% de folga (o eye_above_base
            // depende do raio, entao converge em poucas passadas).
            for ( int pass = 0; pass < 4; ++pass )
            {
                const float need = farthest( size );
                if ( need <= far_dist * 0.92f ) break;
                size = std::max( 1000.0f, size * ( far_dist * 0.92f ) / need );
            }
            if ( std::fabs( far_dist - this->m_logged_far ) > 0.05f * far_dist || ( size < wanted ) != this->m_logged_clamped )
            {
                this->m_logged_far = far_dist;
                this->m_logged_clamped = size < wanted;
                diag::writef( diag::level::info, "[sky chams] far plane %.0f u -> size %.0f (wanted %.0f)", far_dist, size, wanted );
            }
        }
        else if ( this->m_logged_far >= 0.0f )
        {
            this->m_logged_far = -1.0f;
            diag::writef( diag::level::info, "[sky chams] no finite far plane in view matrix -> size %.0f", size );
        }

        const auto scale = size / this->m_native_radius;
        if ( std::fabs( scale - this->m_applied_scale ) > 1e-4f * scale )
        {
            memory::call<void>( set_scale, entity, scale );
            this->m_applied_scale = scale;
        }

        // Segue a POSICAO da camera (nunca o angulo: o ceu nao gira com a mira).
        // Hemisferio: base 15% do raio abaixo do olho, pra cobrir o horizonte.
        // Olho tirado da matriz: g_view.origin() vem (0 0 0) desde 10-03.
        auto position = camera.eye;
        position.z -= hemisphere
            ? this->m_native_min_z * scale + 0.15f * size
            : this->m_native_center_z * scale;
        position.z += height_offset;
        memory::call<void>( set_origin, entity, &position );

        this->m_entity.store( entity, std::memory_order_release );
    }

} // namespace features::world
