// Teste offline do live sky (camadas do sky_prelude.hlsli amphs_live_*):
//   sky_live_test.exe <fonte.hlsl montada> <pasta de saida>
// A fonte e' common + prelude + pack + entry (tools: tests/run_sky_live_test.bat
// monta com um pack de gradiente). Renderiza cenarios fixos em PPM (ACES,
// exposicao 1) e mede GPU ms em 1920x1080 com tudo ligado.
// Espelha sky_constants/camera_rays de sky_shader.cpp (manter em sincronia).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>
#include <fstream>
#include <sstream>

#include "../project/core/features/world/impl/postfx/postfx_vs.inc"

namespace {

    struct sky_constants
    {
        float param[ 8 ];
        float primary[ 4 ], secondary[ 4 ], frame[ 4 ], sky[ 4 ], vp[ 4 ];
        float ray_c[ 4 ], ray_x[ 4 ], ray_y[ 4 ];
        float rot0[ 4 ], rot1[ 4 ], rot2[ 4 ], face[ 4 ];
        float live_base[ 4 ], live_top[ 4 ], live_bottom[ 4 ];
        float live_cloud[ 4 ], live_cloud_col[ 4 ], live_cloud2[ 4 ];
        float live_storm[ 4 ], live_misc[ 4 ];
        float live_orb[ 4 ], live_orb_col[ 4 ], live_orb2[ 4 ];
        float live_aurora[ 4 ], live_aurora_a[ 4 ], live_aurora_b[ 4 ];
        float live_fx[ 4 ], live_fx_col[ 4 ];
    };
    static_assert( sizeof( sky_constants ) == 480 );

    ID3D11Device* g_dev{};
    ID3D11DeviceContext* g_ctx{};
    ID3D11Buffer* g_cb{};
    ID3D11VertexShader* g_vs{};

    void make_matrix( float m[ 4 ][ 4 ], float pitch_up_deg, float yaw_deg, float hfov_deg, float aspect )
    {
        const float p = pitch_up_deg * 3.14159265f / 180.0f, y = yaw_deg * 3.14159265f / 180.0f;
        const float f[ 3 ]{ std::cos( p ) * std::cos( y ), std::cos( p ) * std::sin( y ), std::sin( p ) };
        const float r[ 3 ]{ std::sin( y ), -std::cos( y ), 0.0f };
        const float u[ 3 ]{ r[ 1 ] * f[ 2 ] - r[ 2 ] * f[ 1 ], r[ 2 ] * f[ 0 ] - r[ 0 ] * f[ 2 ], r[ 0 ] * f[ 1 ] - r[ 1 ] * f[ 0 ] };
        const float fx = 1.0f / std::tan( hfov_deg * 0.5f * 3.14159265f / 180.0f );
        const float fy = fx * aspect;
        for ( int i = 0; i < 3; ++i )
        {
            m[ 0 ][ i ] = r[ i ] * fx;
            m[ 1 ][ i ] = u[ i ] * fy;
            m[ 2 ][ i ] = f[ i ] * 0.001f;
            m[ 3 ][ i ] = f[ i ];
        }
        m[ 0 ][ 3 ] = m[ 1 ][ 3 ] = m[ 3 ][ 3 ] = 0.0f;
        m[ 2 ][ 3 ] = 1.0f;
    }

    void camera_rays( sky_constants& c, const float m[ 4 ][ 4 ] )
    {
        const double a[ 3 ][ 3 ]{
            { m[ 0 ][ 0 ], m[ 0 ][ 1 ], m[ 0 ][ 2 ] },
            { m[ 1 ][ 0 ], m[ 1 ][ 1 ], m[ 1 ][ 2 ] },
            { m[ 3 ][ 0 ], m[ 3 ][ 1 ], m[ 3 ][ 2 ] },
        };
        const double det = a[ 0 ][ 0 ] * ( a[ 1 ][ 1 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 1 ] )
                         - a[ 0 ][ 1 ] * ( a[ 1 ][ 0 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 0 ] )
                         + a[ 0 ][ 2 ] * ( a[ 1 ][ 0 ] * a[ 2 ][ 1 ] - a[ 1 ][ 1 ] * a[ 2 ][ 0 ] );
        double inv[ 3 ][ 3 ]{};
        inv[ 0 ][ 0 ] = ( a[ 1 ][ 1 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 1 ] ) / det;
        inv[ 0 ][ 1 ] = ( a[ 0 ][ 2 ] * a[ 2 ][ 1 ] - a[ 0 ][ 1 ] * a[ 2 ][ 2 ] ) / det;
        inv[ 0 ][ 2 ] = ( a[ 0 ][ 1 ] * a[ 1 ][ 2 ] - a[ 0 ][ 2 ] * a[ 1 ][ 1 ] ) / det;
        inv[ 1 ][ 0 ] = ( a[ 1 ][ 2 ] * a[ 2 ][ 0 ] - a[ 1 ][ 0 ] * a[ 2 ][ 2 ] ) / det;
        inv[ 1 ][ 1 ] = ( a[ 0 ][ 0 ] * a[ 2 ][ 2 ] - a[ 0 ][ 2 ] * a[ 2 ][ 0 ] ) / det;
        inv[ 1 ][ 2 ] = ( a[ 0 ][ 2 ] * a[ 1 ][ 0 ] - a[ 0 ][ 0 ] * a[ 1 ][ 2 ] ) / det;
        inv[ 2 ][ 0 ] = ( a[ 1 ][ 0 ] * a[ 2 ][ 1 ] - a[ 1 ][ 1 ] * a[ 2 ][ 0 ] ) / det;
        inv[ 2 ][ 1 ] = ( a[ 0 ][ 1 ] * a[ 2 ][ 0 ] - a[ 0 ][ 0 ] * a[ 2 ][ 1 ] ) / det;
        inv[ 2 ][ 2 ] = ( a[ 0 ][ 0 ] * a[ 1 ][ 1 ] - a[ 0 ][ 1 ] * a[ 1 ][ 0 ] ) / det;
        for ( int i = 0; i < 3; ++i )
        {
            c.ray_x[ i ] = static_cast< float >( inv[ i ][ 0 ] );
            c.ray_y[ i ] = static_cast< float >( inv[ i ][ 1 ] );
            c.ray_c[ i ] = static_cast< float >( inv[ i ][ 2 ] );
        }
    }

    float srgb( int v )
    {
        const float c = v / 255.0f;
        return c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f );
    }
    void rgb( float* o, int r, int g, int b, float mul = 1.0f ) { o[ 0 ] = srgb( r ) * mul; o[ 1 ] = srgb( g ) * mul; o[ 2 ] = srgb( b ) * mul; }

    void orb_dir( sky_constants& c, float height_deg, float dir_deg, float size )
    {
        const float h = height_deg * 3.14159265f / 180.0f, a = dir_deg * 3.14159265f / 180.0f;
        c.live_orb[ 0 ] = std::cos( h ) * std::cos( a );
        c.live_orb[ 1 ] = std::cos( h ) * std::sin( a );
        c.live_orb[ 2 ] = std::sin( h );
        c.live_orb[ 3 ] = 0.03f * size;
    }

    struct target
    {
        ID3D11Texture2D* tex{};
        ID3D11RenderTargetView* rtv{};
        ID3D11Texture2D* staging{};
        UINT w{}, h{};
    };

    target make_target( UINT w, UINT h )
    {
        target t{};
        t.w = w; t.h = h;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w; td.Height = h; td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        g_dev->CreateTexture2D( &td, nullptr, &t.tex );
        g_dev->CreateRenderTargetView( t.tex, nullptr, &t.rtv );
        td.BindFlags = 0;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        g_dev->CreateTexture2D( &td, nullptr, &t.staging );
        return t;
    }

    void draw( target& t, ID3D11PixelShader* ps, const sky_constants& c )
    {
        D3D11_MAPPED_SUBRESOURCE m{};
        g_ctx->Map( g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m );
        std::memcpy( m.pData, &c, sizeof( c ) );
        g_ctx->Unmap( g_cb, 0 );
        D3D11_VIEWPORT vp{ 0, 0, static_cast< float >( t.w ), static_cast< float >( t.h ), 0, 1 };
        g_ctx->OMSetRenderTargets( 1, &t.rtv, nullptr );
        g_ctx->RSSetViewports( 1, &vp );
        g_ctx->VSSetShader( g_vs, nullptr, 0 );
        g_ctx->PSSetShader( ps, nullptr, 0 );
        g_ctx->PSSetConstantBuffers( 0, 1, &g_cb );
        g_ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
        g_ctx->Draw( 3, 0 );
    }

    int save( target& t, const std::string& path )
    {
        g_ctx->CopyResource( t.staging, t.tex );
        D3D11_MAPPED_SUBRESOURCE m{};
        if ( FAILED( g_ctx->Map( t.staging, 0, D3D11_MAP_READ, 0, &m ) ) ) return 1;
        FILE* f = std::fopen( path.c_str( ), "wb" );
        int bad = 0;
        std::fprintf( f, "P6\n%u %u\n255\n", t.w, t.h );
        for ( UINT y = 0; y < t.h; ++y )
        {
            const float* row = reinterpret_cast< const float* >( static_cast< const char* >( m.pData ) + y * m.RowPitch );
            for ( UINT x = 0; x < t.w; ++x )
                for ( int k = 0; k < 3; ++k )
                {
                    float v = row[ x * 4 + k ];
                    if ( !std::isfinite( v ) ) { ++bad; v = 0.0f; }
                    v = std::clamp( ( v * ( 2.51f * v + 0.03f ) ) / ( v * ( 2.43f * v + 0.59f ) + 0.14f ), 0.0f, 1.0f );
                    v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow( v, 1.0f / 2.4f ) - 0.055f;
                    std::fputc( static_cast< int >( v * 255.0f + 0.5f ), f );
                }
        }
        std::fclose( f );
        g_ctx->Unmap( t.staging, 0 );
        return bad;
    }

} // namespace

int main( int argc, char** argv )
{
    if ( argc < 3 ) { std::printf( "uso: sky_live_test <fonte.hlsl> <saida>\n" ); return 2; }
    std::ifstream in( argv[ 1 ], std::ios::binary );
    std::stringstream ss;
    ss << in.rdbuf( );
    const std::string src = ss.str( );
    const std::string out = argv[ 2 ];

    D3D_FEATURE_LEVEL fl{};
    if ( FAILED( D3D11CreateDevice( nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx ) ) )
        return 2;
    ID3DBlob* code{};
    ID3DBlob* err{};
    if ( FAILED( D3DCompile( src.data( ), src.size( ), "live.hlsl", nullptr, nullptr, "amphs_ps_live", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err ) ) )
    {
        std::printf( "compile failed:\n%s\n", err ? static_cast< const char* >( err->GetBufferPointer( ) ) : "?" );
        return 1;
    }
    ID3D11PixelShader* ps{};
    g_dev->CreatePixelShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &ps );
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof( sky_constants );
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    g_dev->CreateBuffer( &bd, nullptr, &g_cb );
    g_dev->CreateVertexShader( g_postfx_vs_bytecode, sizeof( g_postfx_vs_bytecode ), nullptr, &g_vs );
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs{};
    g_dev->CreateRasterizerState( &rd, &rs );
    g_ctx->RSSetState( rs );

    const UINT W = 960, H = 540;
    target shot = make_target( W, H );

    // base comum: pack de gradiente (dia), camera 25 graus pra cima
    const auto base = [ & ]( float pitch, float yaw ) {
        sky_constants c{};
        for ( int i = 0; i < 4; ++i ) c.primary[ i ] = c.secondary[ i ] = 1.0f;
        c.frame[ 0 ] = c.frame[ 1 ] = 1024.0f; c.frame[ 2 ] = 1.0f / 1024.0f;
        c.sky[ 0 ] = 10.0f; c.sky[ 1 ] = 1.0f;
        c.rot0[ 0 ] = c.rot1[ 1 ] = c.rot2[ 2 ] = 1.0f;
        c.vp[ 2 ] = 1.0f / W; c.vp[ 3 ] = 1.0f / H;
        float m[ 4 ][ 4 ]{};
        make_matrix( m, pitch, yaw, 100.0f, float( W ) / H );
        camera_rays( c, m );
        c.live_base[ 1 ] = 1.0f;
        rgb( c.live_top, 18, 28, 58 );
        rgb( c.live_bottom, 92, 110, 150 );
        return c;
    };
    const auto clouds = [ ]( sky_constants& c, float cover, int style ) {
        c.live_cloud[ 0 ] = cover; c.live_cloud[ 1 ] = 1.6f; c.live_cloud[ 2 ] = 3.0f; c.live_cloud[ 3 ] = 1.0f;
        rgb( c.live_cloud_col, 236, 240, 248 ); c.live_cloud_col[ 3 ] = 1.0f;
        c.live_cloud2[ 0 ] = 0.35f; c.live_cloud2[ 1 ] = 1.0f; c.live_cloud2[ 2 ] = 0.3f; c.live_cloud2[ 3 ] = 2.0f;
        c.live_misc[ 1 ] = float( style ); c.live_misc[ 2 ] = 0.785f;
    };

    int bad = 0;
    struct shot_def { const char* name; sky_constants c; };
    std::vector<shot_def> shots;

    { auto c = base( 25, 30 ); clouds( c, 0.45f, 0 ); shots.push_back( { "01_clouds_puffy", c } ); }
    { auto c = base( 25, 30 ); clouds( c, 0.5f, 1 ); shots.push_back( { "02_clouds_wispy", c } ); }
    { auto c = base( 25, 30 ); clouds( c, 0.5f, 2 ); shots.push_back( { "03_clouds_layered", c } ); }
    {
        auto c = base( 15, 30 ); clouds( c, 0.4f, 0 );
        orb_dir( c, 18.0f, 30.0f, 1.0f ); rgb( c.live_orb_col, 255, 238, 205, 6.0f ); c.live_orb_col[ 3 ] = 0.6f;
        c.live_fx[ 2 ] = 1.0f; rgb( c.live_fx_col, 255, 140, 80 );
        shots.push_back( { "04_sun_horizon", c } );
    }
    {
        // storm: 5 janelas/s -> sempre aceso; fase 0 da janela
        auto c = base( 15, 30 ); clouds( c, 0.5f, 0 );
        c.live_storm[ 0 ] = 5.0f; c.live_storm[ 1 ] = 1.0f; c.live_storm[ 2 ] = 20.0f; c.live_storm[ 3 ] = 0.6f;
        c.live_misc[ 0 ] = 1.0f; c.live_misc[ 3 ] = 0.35f;
        shots.push_back( { "05_storm_bolt", c } );
        auto dark = c;
        dark.live_storm[ 0 ] = 0.0f;   // sem relampago no quadro
        shots.push_back( { "05b_storm_dark", dark } );
        for ( int yaw = 0; yaw < 360; yaw += 60 )
        {
            auto c2 = c;
            float m[ 4 ][ 4 ]{};
            make_matrix( m, 15.0f, float( yaw ), 100.0f, float( W ) / H );
            camera_rays( c2, m );
            static char nm[ 6 ][ 32 ];
            std::snprintf( nm[ yaw / 60 ], 32, "05_storm_yaw%03d", yaw );
            shots.push_back( { nm[ yaw / 60 ], c2 } );
        }
    }
    {
        auto c = base( 35, 30 );
        rgb( c.live_top, 3, 5, 14 ); rgb( c.live_bottom, 10, 16, 34 ); c.live_base[ 0 ] = 1.0f;
        orb_dir( c, 40.0f, 10.0f, 1.4f ); rgb( c.live_orb_col, 230, 235, 255, 3.0f ); c.live_orb_col[ 3 ] = 0.5f;
        c.live_orb2[ 0 ] = 1.0f; c.live_orb2[ 1 ] = 0.35f;
        c.live_aurora[ 0 ] = 1.0f; c.live_aurora[ 1 ] = 8.0f; c.live_aurora[ 2 ] = 1.0f; c.live_aurora[ 3 ] = 1.0f;
        rgb( c.live_aurora_a, 50, 255, 150 ); rgb( c.live_aurora_b, 157, 70, 255 );
        c.live_fx[ 0 ] = 20.0f; c.live_fx[ 1 ] = 0.6f; c.live_storm[ 2 ] = 7.3f;
        shots.push_back( { "06_night_moon_aurora", c } );
    }
    {
        auto c = base( 30, 30 );
        rgb( c.live_top, 3, 5, 14 ); rgb( c.live_bottom, 20, 12, 40 ); c.live_base[ 0 ] = 1.0f;
        orb_dir( c, 30.0f, 40.0f, 2.5f ); rgb( c.live_orb_col, 255, 210, 160, 2.0f ); c.live_orb_col[ 3 ] = 0.3f;
        c.live_orb2[ 0 ] = 2.0f;
        c.live_fx[ 1 ] = 0.8f;
        shots.push_back( { "07_ringed_planet", c } );
    }
    {
        auto c = base( 15, 30 );
        orb_dir( c, 12.0f, 210.0f, 1.0f );   // astro atras da camera
        c.live_orb[ 3 ] = 0.0f;              // escondido, so a direcao
        c.live_fx[ 3 ] = 1.0f;
        clouds( c, 0.2f, 0 );
        shots.push_back( { "08_rainbow", c } );
    }

    // close-ups: meteoros (ceu de noite, olhando alto) em 6 instantes
    static char meteor_names[ 6 ][ 32 ];
    for ( int k = 0; k < 6; ++k )
    {
        auto c = base( 50, 30 );
        float m[ 4 ][ 4 ]{};
        make_matrix( m, 50.0f, 30.0f + k * 60.0f, 120.0f, float( W ) / H );
        camera_rays( c, m );
        rgb( c.live_top, 3, 5, 14 ); rgb( c.live_bottom, 10, 16, 34 ); c.live_base[ 0 ] = 1.0f;
        c.live_fx[ 0 ] = 3.0f; c.live_fx[ 1 ] = 0.5f;
        c.live_storm[ 2 ] = 30.0f + k * 1.37f;
        std::snprintf( meteor_names[ k ], 32, "09_meteors_%d", k );
        shots.push_back( { meteor_names[ k ], c } );
    }
    // close-ups: raios, camera virada pro ponto do relampago (mesmo hash do shader)
    const auto hash3 = [ ]( float x, float y, float z ) {
        float p[ 3 ]{ x * 0.1031f, y * 0.1030f, z * 0.0973f };
        for ( auto& v : p ) v -= std::floor( v );
        const float dd = p[ 0 ] * ( p[ 1 ] + 33.33f ) + p[ 1 ] * ( p[ 2 ] + 33.33f ) + p[ 2 ] * ( p[ 0 ] + 33.33f );
        for ( auto& v : p ) v += dd;
        const float r = ( p[ 0 ] + p[ 1 ] ) * p[ 2 ];
        return r - std::floor( r );
    };
    static char bolt_names[ 6 ][ 32 ];
    for ( int k = 0; k < 6; ++k )
    {
        const float rt = 40.02f + k * 0.8f;             // base = floor(slot/4) muda a cada 0.8 s
        const float bslot = std::floor( std::floor( rt * 5.0f ) / 4.0f );
        const float az = hash3( bslot, 5.1f, 1.9f ) * 360.0f;
        const float el = ( 0.18f + 0.42f * hash3( bslot, 8.8f, 4.2f ) ) * 57.29578f;
        auto c = base( el * 0.45f, az );
        clouds( c, 0.5f, 0 );
        c.live_storm[ 0 ] = 5.0f; c.live_storm[ 1 ] = 1.0f; c.live_storm[ 2 ] = rt; c.live_storm[ 3 ] = 0.6f;
        c.live_misc[ 0 ] = 1.0f; c.live_misc[ 3 ] = 0.35f;
        std::snprintf( bolt_names[ k ], 32, "10_bolt_%d", k );
        shots.push_back( { bolt_names[ k ], c } );
    }

    for ( auto& s : shots )
    {
        draw( shot, ps, s.c );
        const int b = save( shot, out + "\\" + s.name + ".ppm" );
        if ( b ) std::printf( "NaN em %s: %d\n", s.name, b );
        bad += b;
    }

    // camadas presas ao mundo: girar o domo (rotation/spin do pack, rot0..2) nao
    // pode mexer em nuvem/astro/aurora. Base = pack de gradiente (simetrico em Z).
    {
        auto c = shots[ 3 ].c;   // nuvens + sol + horizonte
        c.live_aurora[ 0 ] = 1.0f; c.live_aurora[ 2 ] = 1.0f; c.live_aurora[ 3 ] = 1.0f;
        rgb( c.live_aurora_a, 50, 255, 150 ); rgb( c.live_aurora_b, 157, 70, 255 );
        const auto grab = [ & ]( const sky_constants& k ) {
            draw( shot, ps, k );
            g_ctx->CopyResource( shot.staging, shot.tex );
            D3D11_MAPPED_SUBRESOURCE m{};
            std::vector<float> px( std::size_t( W ) * H * 4 );
            g_ctx->Map( shot.staging, 0, D3D11_MAP_READ, 0, &m );
            for ( UINT y = 0; y < H; ++y )
                std::memcpy( &px[ std::size_t( y ) * W * 4 ], static_cast< const char* >( m.pData ) + y * m.RowPitch, W * 16 );
            g_ctx->Unmap( shot.staging, 0 );
            return px;
        };
        const auto a = grab( c );
        auto r = c;
        r.rot0[ 0 ] = 0.0f; r.rot0[ 1 ] = -1.0f; r.rot1[ 0 ] = 1.0f; r.rot1[ 1 ] = 0.0f;   // 90 graus em Z
        const auto b = grab( r );
        double diff = 0.0;
        for ( std::size_t i = 0; i < a.size( ); ++i ) diff = std::max( diff, double( std::fabs( a[ i ] - b[ i ] ) ) );
        std::printf( "world-locked layers: max diff with dome rotated 90 deg = %.6f\n", diff );
        if ( diff > 1e-4 ) { std::printf( "FAIL: layers follow the dome rotation\n" ); ++bad; }
    }

    // custo: tudo ligado em 1920x1080
    target big = make_target( 1920, 1080 );
    auto all = shots[ 3 ].c;
    all.live_aurora[ 0 ] = 1.0f; all.live_aurora[ 2 ] = 1.0f; all.live_aurora[ 3 ] = 1.0f;
    all.live_fx[ 0 ] = 1.0f; all.live_fx[ 1 ] = 0.6f; all.live_fx[ 3 ] = 0.6f;
    all.live_storm[ 0 ] = 0.4f; all.live_storm[ 1 ] = 1.0f; all.live_storm[ 3 ] = 0.3f; all.live_misc[ 0 ] = 1.0f;
    all.live_misc[ 1 ] = 2.0f;
    all.vp[ 2 ] = 1.0f / 1920.0f; all.vp[ 3 ] = 1.0f / 1080.0f;
    D3D11_QUERY_DESC qd{ D3D11_QUERY_TIMESTAMP, 0 }, qdj{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query *q0{}, *q1{}, *qj{};
    g_dev->CreateQuery( &qd, &q0 ); g_dev->CreateQuery( &qd, &q1 ); g_dev->CreateQuery( &qdj, &qj );
    for ( int i = 0; i < 5; ++i ) draw( big, ps, all );
    g_ctx->Begin( qj );
    g_ctx->End( q0 );
    for ( int i = 0; i < 20; ++i ) draw( big, ps, all );
    g_ctx->End( q1 );
    g_ctx->End( qj );
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    while ( g_ctx->GetData( qj, &dj, sizeof( dj ), 0 ) != S_OK ) Sleep( 1 );
    UINT64 t0{}, t1{};
    while ( g_ctx->GetData( q0, &t0, sizeof( t0 ), 0 ) != S_OK ) Sleep( 1 );
    while ( g_ctx->GetData( q1, &t1, sizeof( t1 ), 0 ) != S_OK ) Sleep( 1 );
    std::printf( "all layers 1080p: %.2f ms/frame\n", double( t1 - t0 ) / double( dj.Frequency ) * 1000.0 / 20.0 );
    auto off = all;
    off.live_base[ 1 ] = 0.0f;
    g_ctx->End( q0 );
    for ( int i = 0; i < 20; ++i ) draw( big, ps, off );
    g_ctx->End( q1 );
    g_ctx->Begin( qj ); g_ctx->End( qj );
    while ( g_ctx->GetData( q0, &t0, sizeof( t0 ), 0 ) != S_OK ) Sleep( 1 );
    while ( g_ctx->GetData( q1, &t1, sizeof( t1 ), 0 ) != S_OK ) Sleep( 1 );
    std::printf( "layers off 1080p: %.2f ms/frame\n", double( t1 - t0 ) / double( dj.Frequency ) * 1000.0 / 20.0 );
    std::printf( bad ? "FAIL (NaN)\n" : "OK\n" );
    return bad ? 1 : 0;
}
