#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>
#include <external/xdraw/xdraw.hpp>
#include "world_geometry.hpp"

// Efeitos animados no plano do chao (shockwave / anel duplo / poeira / faiscas).
// Eram o "jump / land effects" (features/world/impl/jump_fx.cpp); desde
// 2026-10-06 sao os estilos do sound esp, usados em todo evento de som
// (passo, pulo, aterrissagem). So matematica + draw_list: nenhuma leitura de
// memoria do jogo, roda no Present. Clip no near plane em espaco homogeneo
// (sem isso um anel debaixo da camera vira coordenada gigante).
namespace features::esp::ground_fx {

    // ordem = combo do sound esp menos o "classic" (settings sound_esp::style_id - 1)
    enum style : int { shockwave, double_ring, dust, sparks, k_style_count };

    struct v3 { float x{}, y{}, z{}; };

    namespace detail {

        constexpr float k_near_w{ 1.0f };
        constexpr float k_tau{ 6.28318530718f };

        inline v3 operator+( v3 a, v3 b ) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
        inline v3 operator*( v3 a, float k ) { return { a.x * k, a.y * k, a.z * k }; }
        inline float dot( v3 a, v3 b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        inline v3 cross( v3 a, v3 b ) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
        inline v3 normalize( v3 a, v3 fallback )
        {
            const float len = std::sqrt( dot( a, a ) );
            if ( !std::isfinite( len ) || len < 0.0001f ) return fallback;
            return a * ( 1.0f / len );
        }

        // Hash barato e deterministico: cada evento tem as mesmas particulas
        // em todos os frames (sem rand() no render).
        inline float rnd( float seed, int k, int salt )
        {
            std::uint32_t h = static_cast< std::uint32_t >( seed * 65535.0f ) ^ ( static_cast< std::uint32_t >( k ) * 0x9E3779B9u ) ^ ( static_cast< std::uint32_t >( salt ) * 0x85EBCA6Bu );
            h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
            return static_cast< float >( h & 0xffffffu ) / 16777216.0f;
        }

        inline xdraw::color with_alpha( xdraw::color c, float a )
        {
            c.a = static_cast< std::uint8_t >( std::clamp( a, 0.0f, 1.0f ) * 255.0f );
            return c;
        }
        inline xdraw::color mix_rgb( xdraw::color a, xdraw::color b, float t )
        {
            const auto m = [ & ]( std::uint8_t x, std::uint8_t y ) { return static_cast< std::uint8_t >( std::clamp( x + ( y - x ) * t, 0.0f, 255.0f ) ); };
            return { m( a.r, b.r ), m( a.g, b.g ), m( a.b, b.b ), a.a };
        }

        inline float ease_out( float t ) { const float k = 1.0f - std::clamp( t, 0.0f, 1.0f ); return 1.0f - k * k * k; }

        template<class Matrix>
        struct painter
        {
            const Matrix& m;
            float width{}, height{};
            xdraw::draw_list& list;
            xdraw::draw_list* glow{};
            float glow_k{};

            [[nodiscard]] world_geometry::clip_point clip( v3 q ) const
            {
                return { m[ 0 ][ 0 ] * q.x + m[ 0 ][ 1 ] * q.y + m[ 0 ][ 2 ] * q.z + m[ 0 ][ 3 ],
                         m[ 1 ][ 0 ] * q.x + m[ 1 ][ 1 ] * q.y + m[ 1 ][ 2 ] * q.z + m[ 1 ][ 3 ],
                         m[ 3 ][ 0 ] * q.x + m[ 3 ][ 1 ] * q.y + m[ 3 ][ 2 ] * q.z + m[ 3 ][ 3 ] };
            }
            void screen( world_geometry::clip_point c, float& x, float& y ) const
            {
                x = width * 0.5f * ( 1.0f + c.x / c.w );
                y = height * 0.5f * ( 1.0f - c.y / c.w );
            }
            // Segmento 3D com clip no near plane. false = inteiro atras da camera.
            bool segment( v3 a, v3 b, float& x0, float& y0, float& x1, float& y1 ) const
            {
                auto pa = clip( a ), pb = clip( b );
                if ( !world_geometry::finite( pa ) || !world_geometry::finite( pb ) ) return false;
                if ( pa.w < k_near_w && pb.w < k_near_w ) return false;
                if ( pa.w < k_near_w ) pa = world_geometry::mix( pa, pb, ( k_near_w - pa.w ) / ( pb.w - pa.w ) );
                if ( pb.w < k_near_w ) pb = world_geometry::mix( pb, pa, ( k_near_w - pb.w ) / ( pa.w - pb.w ) );
                screen( pa, x0, y0 );
                screen( pb, x1, y1 );
                return true;
            }
            // Raio em pixels de algo com `world_radius` no ponto p (0 = atras).
            [[nodiscard]] float pixel_radius( v3 p, v3 side, float world_radius ) const
            {
                const auto a = clip( p ), b = clip( p + side * world_radius );
                if ( !world_geometry::finite( a ) || !world_geometry::finite( b ) || a.w < k_near_w || b.w < k_near_w ) return 0.0f;
                float x0, y0, x1, y1;
                screen( a, x0, y0 );
                screen( b, x1, y1 );
                return std::hypot( x1 - x0, y1 - y0 );
            }
        };

        // Contorno fechado de pontos em clip space: corta nos trechos atras da
        // camera e desenha cada trecho visivel como polyline aberta.
        template<class P>
        void stroke( const P& p, xdraw::draw_list& dl, const world_geometry::clip_point* pts, int n, xdraw::color col, float thick )
        {
            if ( n < 2 || col.a == 0 ) return;
            bool all_front = true;
            for ( int i = 0; i < n; ++i )
            {
                if ( !world_geometry::finite( pts[ i ] ) ) return;
                all_front = all_front && pts[ i ].w >= k_near_w;
            }
            std::vector<float> run;
            run.reserve( static_cast< std::size_t >( n ) * 2 + 4 );
            if ( all_front )
            {
                for ( int i = 0; i < n; ++i ) { float x, y; p.screen( pts[ i ], x, y ); run.push_back( x ); run.push_back( y ); }
                dl.polyline( run, col, true, thick, true );
                return;
            }
            const auto flush = [ & ] { if ( run.size( ) >= 4 ) dl.polyline( run, col, false, thick, true ); run.clear( ); };
            for ( int i = 0; i < n; ++i )
            {
                auto a = pts[ i ], b = pts[ ( i + 1 ) % n ];
                const bool ia = a.w >= k_near_w, ib = b.w >= k_near_w;
                if ( !ia && !ib ) { flush( ); continue; }
                if ( !ia ) a = world_geometry::mix( a, b, ( k_near_w - a.w ) / ( b.w - a.w ) );
                if ( !ib ) b = world_geometry::mix( b, a, ( k_near_w - b.w ) / ( a.w - b.w ) );
                float x, y;
                if ( run.empty( ) || !ia ) { flush( ); p.screen( a, x, y ); run.push_back( x ); run.push_back( y ); }
                p.screen( b, x, y ); run.push_back( x ); run.push_back( y );
                if ( !ib ) flush( );
            }
            flush( );
        }

        // Anel no plano (u,v) em torno de c: faixa translucida de largura
        // `band` + borda externa forte + borda interna fraca.
        template<class P>
        void ring( const P& p, v3 c, v3 u, v3 v, float radius, float band, xdraw::color col, float alpha, float edge_px )
        {
            constexpr int n = 48;
            if ( radius <= 0.5f || alpha <= 0.0f ) return;
            const float r_in = std::max( radius - band, 0.0f );
            std::array<world_geometry::clip_point, n> outer{}, inner{};
            bool any_front = false;
            for ( int i = 0; i < n; ++i )
            {
                const float a = k_tau * static_cast< float >( i ) / n;
                const v3 dir = u * std::cos( a ) + v * std::sin( a );
                outer[ i ] = p.clip( c + dir * radius );
                inner[ i ] = p.clip( c + dir * r_in );
                if ( !world_geometry::finite( outer[ i ] ) || !world_geometry::finite( inner[ i ] ) ) return;
                any_front = any_front || outer[ i ].w >= k_near_w || inner[ i ].w >= k_near_w;
            }
            if ( !any_front ) return;

            const auto fill = with_alpha( col, alpha * 0.32f );
            if ( fill.a > 0 && band > 0.25f )
            {
                for ( int i = 0; i < n; ++i )
                {
                    const int j = ( i + 1 ) % n;
                    const world_geometry::clip_point quad[ 4 ]{ outer[ i ], outer[ j ], inner[ j ], inner[ i ] };
                    if ( quad[ 0 ].w >= k_near_w && quad[ 1 ].w >= k_near_w && quad[ 2 ].w >= k_near_w && quad[ 3 ].w >= k_near_w )
                    {
                        float pts[ 8 ];
                        for ( int k = 0; k < 4; ++k ) p.screen( quad[ k ], pts[ k * 2 ], pts[ k * 2 + 1 ] );
                        // sem aa: quads vizinhos com aa deixam costura visivel
                        p.list.convex_filled( pts, fill, false );
                        continue;
                    }
                    const auto clipped = world_geometry::clip_near( std::span<const world_geometry::clip_point>{ quad, 4 }, k_near_w );
                    if ( clipped.size( ) < 3 ) continue;
                    std::vector<float> pts;
                    pts.reserve( clipped.size( ) * 2 );
                    for ( const auto q : clipped ) { float x, y; p.screen( q, x, y ); pts.push_back( x ); pts.push_back( y ); }
                    p.list.convex_filled( pts, fill, false );
                }
            }
            stroke( p, p.list, outer.data( ), n, with_alpha( col, alpha ), edge_px );
            if ( band > 0.25f && r_in > 0.5f ) stroke( p, p.list, inner.data( ), n, with_alpha( col, alpha * 0.45f ), 1.0f );
            if ( p.glow ) stroke( p, *p.glow, outer.data( ), n, with_alpha( col, alpha * p.glow_k ), edge_px + 2.0f );
        }

        template<class P>
        void draw_shockwave( const P& p, v3 c, v3 u, v3 v, float radius, float t, xdraw::color col, float alpha )
        {
            const float r = radius * ( 0.15f + 0.85f * ease_out( t ) );
            const float band = radius * 0.2f * ( 1.0f - t ) + 1.0f;
            const float fade = std::pow( 1.0f - t, 1.5f ) * alpha;
            ring( p, c, u, v, r, band, col, fade, 1.0f + 2.0f * ( 1.0f - t ) );
        }

        template<class P>
        void draw_dust( const P& p, v3 c, v3 n, v3 u, v3 v, float radius, float t, float seed, xdraw::color col, float alpha )
        {
            constexpr int count = 18;
            const auto dust = mix_rgb( col, xdraw::color{ 205, 200, 195, 255 }, 0.35f );
            const float fade = std::pow( 1.0f - t, 1.4f ) * alpha;
            if ( fade <= 0.0f ) return;
            const auto at = [ & ]( int k, float tt ) -> v3 {
                const float ang = k_tau * ( static_cast< float >( k ) + rnd( seed, k, 1 ) * 0.7f ) / count;
                const float sp = 0.65f + 0.5f * rnd( seed, k, 2 );
                const float lift = radius * 0.22f * sp * ( 0.5f + rnd( seed, k, 3 ) ) * std::sin( 3.14159265f * std::clamp( tt * 1.3f, 0.0f, 1.0f ) );
                const float dist = radius * ( 0.12f + 0.95f * ease_out( tt ) * sp );
                return c + ( u * std::cos( ang ) + v * std::sin( ang ) ) * dist + n * lift;
            };
            for ( int k = 0; k < count; ++k )
            {
                const v3 head = at( k, t ), tail = at( k, std::max( t - 0.08f, 0.0f ) );
                float x0, y0, x1, y1;
                if ( !p.segment( tail, head, x0, y0, x1, y1 ) ) continue;
                const float line[ 4 ]{ x0, y0, x1, y1 };
                p.list.polyline( line, with_alpha( dust, fade * 0.8f ), false, 1.5f, true );
                const float pr = std::clamp( p.pixel_radius( head, u, radius * 0.05f * ( 1.0f - 0.5f * t ) ), 0.0f, 12.0f );
                if ( pr >= 0.75f ) p.list.circle_filled( x1, y1, pr, with_alpha( dust, fade * 0.6f ), 10, true );
                if ( p.glow ) p.glow->polyline( line, with_alpha( dust, fade * p.glow_k ), false, 3.0f, true );
            }
            // poeira baixa: anel bem fraco por baixo
            ring( p, c, u, v, radius * ( 0.1f + 0.75f * ease_out( t ) ), radius * 0.35f, dust, fade * 0.35f, 1.0f );
        }

        template<class P>
        void draw_sparks( const P& p, v3 c, v3 n, v3 u, v3 v, float radius, float t, float seed, xdraw::color col, float alpha )
        {
            constexpr int count = 14;
            const auto spark = mix_rgb( col, xdraw::color{ 255, 255, 255, 255 }, 0.45f );
            const float fade = ( t < 0.6f ? 1.0f : std::clamp( ( 1.0f - t ) / 0.4f, 0.0f, 1.0f ) ) * alpha;
            if ( fade <= 0.0f ) return;
            const auto at = [ & ]( int k, float tt ) -> v3 {
                tt = std::clamp( tt, 0.0f, 1.0f );
                const float ang = k_tau * ( static_cast< float >( k ) + rnd( seed, k, 4 ) * 0.8f ) / count;
                const float sp = 0.7f + 0.6f * rnd( seed, k, 5 );
                const float up = 0.5f + 0.8f * rnd( seed, k, 6 );
                const float dist = radius * 1.3f * sp * ( 1.0f - ( 1.0f - tt ) * ( 1.0f - tt ) );
                const float h = radius * 0.9f * up * 4.0f * tt * ( 1.0f - tt );
                return c + ( u * std::cos( ang ) + v * std::sin( ang ) ) * dist + n * h;
            };
            for ( int k = 0; k < count; ++k )
            {
                float x0, y0, x1, y1;
                if ( !p.segment( at( k, t - 0.06f ), at( k, t ), x0, y0, x1, y1 ) ) continue;
                const float line[ 4 ]{ x0, y0, x1, y1 };
                p.list.polyline( line, with_alpha( spark, fade ), false, 1.6f, true );
                if ( p.glow ) p.glow->polyline( line, with_alpha( col, fade * p.glow_k ), false, 3.5f, true );
            }
            // flash curto no ponto de contato
            if ( t < 0.35f ) ring( p, c, u, v, radius * ( 0.1f + 0.4f * ( t / 0.35f ) ), 0.0f, spark, fade * ( 1.0f - t / 0.35f ), 1.5f );
        }

    } // namespace detail

    // Um efeito no chao. center/normal = ponto e normal do chao; radius = raio
    // maximo em unidades do mundo; t = progresso 0..1 da vida; seed espalha as
    // particulas (fixo por evento); alpha 0..1 multiplica o alpha do color.
    // glow = draw_list do glow (nullptr = sem), glow_k = forca dele.
    template<class Matrix>
    void draw( xdraw::draw_list& list, xdraw::draw_list* glow, float glow_k, const Matrix& matrix, float width, float height,
               int style, v3 center, v3 normal, float radius, float t, float seed, xdraw::color col, float alpha )
    {
        using namespace detail;
        if ( width <= 0.0f || height <= 0.0f || !( t >= 0.0f && t < 1.0f ) || !std::isfinite( radius ) || radius <= 0.5f || alpha <= 0.0f ) return;
        if ( !std::isfinite( center.x ) || !std::isfinite( center.y ) || !std::isfinite( center.z ) ) return;

        // Base ortonormal do chao a partir da normal (parede/teto vira chao reto).
        v3 n = normalize( normal, { 0.0f, 0.0f, 1.0f } );
        if ( n.z < 0.25f ) n = { 0.0f, 0.0f, 1.0f };
        const v3 ref = std::fabs( n.z ) < 0.9f ? v3{ 0.0f, 0.0f, 1.0f } : v3{ 1.0f, 0.0f, 0.0f };
        const v3 u = normalize( cross( ref, n ), { 1.0f, 0.0f, 0.0f } );
        const v3 v = cross( n, u );

        const painter<Matrix> p{ matrix, width, height, list, glow, std::clamp( glow_k, 0.05f, 1.0f ) };
        switch ( std::clamp( style, 0, static_cast< int >( k_style_count ) - 1 ) )
        {
        case double_ring:
        {
            draw_shockwave( p, center, u, v, radius, t, col, alpha );
            const float t2 = ( t - 0.22f ) / 0.78f;
            if ( t2 > 0.0f ) draw_shockwave( p, center, u, v, radius * 0.62f, t2, col, alpha * 0.85f );
            break;
        }
        case dust:
            draw_dust( p, center, n, u, v, radius, t, seed, col, alpha );
            break;
        case sparks:
            draw_sparks( p, center, n, u, v, radius, t, seed, col, alpha );
            break;
        default:
            draw_shockwave( p, center, u, v, radius, t, col, alpha );
            break;
        }
    }

} // namespace features::esp::ground_fx
