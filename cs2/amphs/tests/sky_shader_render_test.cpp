// Teste offline do shader sky (tests/run_sky_shader_tests.bat):
//   * compila cada pack embutido pelo mesmo caminho do runtime (common + prelude
//     + pack + entry, D3DCompile ps_5_0 O3);
//   * renderiza cada ceu de cada pack (camera olhando 20 graus pra cima) em PPM
//     (tonemap ACES so pra olhar) -> out/<pack>_<n>.ppm;
//   * mede GPU ms por frame em 1920x1080 (todos os pixels = pior caso);
//   * modo cached: renderiza o cubemap pelo amphs_ps_face e amostra com o
//     postfx_ps_sky_cube pre-compilado na mesma camera; o erro medio contra o
//     realtime tem que ser pequeno (orientacao das faces certa).
// Espelha o sky_constants/camera_rays de sky_shader.cpp (manter em sincronia).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstdint>
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>

#include "../project/external/lz4/lz4.h"
#include "../project/external/lz4/lz4.c"
#include "../project/core/features/world/impl/postfx/sky_embedded.inc"
#include "../project/core/features/world/impl/postfx/postfx_vs.inc"
#include "../project/core/features/world/impl/postfx/postfx_ps_sky_cube.inc"

namespace {

    struct sky_constants
    {
        float param[ 8 ];
        float primary[ 4 ];
        float secondary[ 4 ];
        float frame[ 4 ];
        float sky[ 4 ];
        float vp[ 4 ];
        float ray_c[ 4 ];
        float ray_x[ 4 ];
        float ray_y[ 4 ];
        float rot0[ 4 ];
        float rot1[ 4 ];
        float rot2[ 4 ];
        float face[ 4 ];
        float live[ 16 ][ 4 ];   // live sky (zero = desligado)
    };
    static_assert( sizeof( sky_constants ) == 480 );

    ID3D11Device* g_dev{};
    ID3D11DeviceContext* g_ctx{};
    int g_fail{};

    void check( bool ok, const char* what )
    {
        if ( !ok ) { std::printf( "FAIL: %s\n", what ); ++g_fail; }
    }

    // world->clip estilo Source (X frente, Y esquerda, Z cima), olho na origem.
    // Linhas: clip x, clip y, clip z (nao usado), clip w.
    void make_matrix( float m[ 4 ][ 4 ], float pitch_up_deg, float yaw_deg, float hfov_deg, float aspect )
    {
        const float p = pitch_up_deg * 3.14159265f / 180.0f, y = yaw_deg * 3.14159265f / 180.0f;
        const float f[ 3 ]{ std::cos( p ) * std::cos( y ), std::cos( p ) * std::sin( y ), std::sin( p ) };
        const float r[ 3 ]{ std::sin( y ), -std::cos( y ), 0.0f };                 // direita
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

    // Copia de sky_shader.cpp camera_rays.
    bool camera_rays( sky_constants& c, const float m[ 4 ][ 4 ] )
    {
        const double a[ 3 ][ 3 ]{
            { m[ 0 ][ 0 ], m[ 0 ][ 1 ], m[ 0 ][ 2 ] },
            { m[ 1 ][ 0 ], m[ 1 ][ 1 ], m[ 1 ][ 2 ] },
            { m[ 3 ][ 0 ], m[ 3 ][ 1 ], m[ 3 ][ 2 ] },
        };
        const double det = a[ 0 ][ 0 ] * ( a[ 1 ][ 1 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 1 ] )
                         - a[ 0 ][ 1 ] * ( a[ 1 ][ 0 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 0 ] )
                         + a[ 0 ][ 2 ] * ( a[ 1 ][ 0 ] * a[ 2 ][ 1 ] - a[ 1 ][ 1 ] * a[ 2 ][ 0 ] );
        if ( std::fabs( det ) < 1e-12 ) return false;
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
        return true;
    }

    ID3D11PixelShader* compile( const std::string& src, const char* name, const char* entry, double& seconds )
    {
        ID3DBlob* code{};
        ID3DBlob* err{};
        const auto t0 = std::chrono::steady_clock::now( );
        const HRESULT hr = D3DCompile( src.data( ), src.size( ), name, nullptr, nullptr, entry, "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err );
        seconds = std::chrono::duration<double>( std::chrono::steady_clock::now( ) - t0 ).count( );
        if ( FAILED( hr ) )
        {
            std::printf( "compile %s %s failed:\n%s\n", name, entry, err ? static_cast< const char* >( err->GetBufferPointer( ) ) : "?" );
            if ( err ) err->Release( );
            ++g_fail;
            return nullptr;
        }
        ID3D11PixelShader* ps{};
        g_dev->CreatePixelShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &ps );
        code->Release( );
        if ( err ) err->Release( );
        return ps;
    }

    ID3D11Buffer* g_cb{};
    ID3D11VertexShader* g_vs{};
    ID3D11SamplerState* g_smp{};

    void write_cb( const sky_constants& c )
    {
        D3D11_MAPPED_SUBRESOURCE m{};
        g_ctx->Map( g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m );
        std::memcpy( m.pData, &c, sizeof( c ) );
        g_ctx->Unmap( g_cb, 0 );
    }

    void draw( ID3D11RenderTargetView* rtv, ID3D11PixelShader* ps, UINT w, UINT h, ID3D11ShaderResourceView* srv = nullptr )
    {
        D3D11_VIEWPORT vp{ 0, 0, static_cast< float >( w ), static_cast< float >( h ), 0, 1 };
        g_ctx->OMSetRenderTargets( 1, &rtv, nullptr );
        g_ctx->RSSetViewports( 1, &vp );
        g_ctx->VSSetShader( g_vs, nullptr, 0 );
        g_ctx->PSSetShader( ps, nullptr, 0 );
        g_ctx->PSSetConstantBuffers( 0, 1, &g_cb );
        g_ctx->PSSetShaderResources( 0, 1, &srv );
        g_ctx->PSSetSamplers( 0, 1, &g_smp );
        g_ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
        g_ctx->Draw( 3, 0 );
        ID3D11ShaderResourceView* null{};
        g_ctx->PSSetShaderResources( 0, 1, &null );
        ID3D11RenderTargetView* nrt{};
        g_ctx->OMSetRenderTargets( 1, &nrt, nullptr );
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

    std::vector<float> read( target& t )
    {
        g_ctx->CopyResource( t.staging, t.tex );
        D3D11_MAPPED_SUBRESOURCE m{};
        std::vector<float> out( static_cast< std::size_t >( t.w ) * t.h * 4 );
        if ( SUCCEEDED( g_ctx->Map( t.staging, 0, D3D11_MAP_READ, 0, &m ) ) )
        {
            for ( UINT y = 0; y < t.h; ++y )
                std::memcpy( &out[ static_cast< std::size_t >( y ) * t.w * 4 ], static_cast< const char* >( m.pData ) + y * m.RowPitch, t.w * 16 );
            g_ctx->Unmap( t.staging, 0 );
        }
        return out;
    }

    float aces( float x ) { return std::clamp( ( x * ( 2.51f * x + 0.03f ) ) / ( x * ( 2.43f * x + 0.59f ) + 0.14f ), 0.0f, 1.0f ); }

    void write_ppm( const char* path, const std::vector<float>& px, UINT w, UINT h, float exposure )
    {
        FILE* f = std::fopen( path, "wb" );
        if ( !f ) return;
        std::fprintf( f, "P6\n%u %u\n255\n", w, h );
        std::vector<unsigned char> row( w * 3 );
        for ( UINT y = 0; y < h; ++y )
        {
            for ( UINT x = 0; x < w; ++x )
                for ( int c = 0; c < 3; ++c )
                {
                    float v = aces( px[ ( static_cast< std::size_t >( y ) * w + x ) * 4 + c ] * exposure );
                    v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow( v, 1.0f / 2.4f ) - 0.055f;
                    row[ x * 3 + c ] = static_cast< unsigned char >( std::clamp( v, 0.0f, 1.0f ) * 255.0f + 0.5f );
                }
            std::fwrite( row.data( ), 1, row.size( ), f );
        }
        std::fclose( f );
    }

    std::string json_field( const std::string& j, const char* key )
    {
        const auto k = j.find( std::string( "\"" ) + key + "\"" );
        if ( k == std::string::npos ) return {};
        auto c = j.find( ':', k );
        auto q1 = j.find( '"', c + 1 );
        auto q2 = j.find( '"', q1 + 1 );
        return j.substr( q1 + 1, q2 - q1 - 1 );
    }

} // namespace

int main( int argc, char** argv )
{
    const char* out_dir = argc > 1 ? argv[ 1 ] : ".";
    const bool warp = argc > 2 && std::string( argv[ 2 ] ) == "warp";
    const bool compile_mode = argc > 3 && std::string( argv[ 3 ] ) == "compile";
    const bool tex_mode = argc > 3 && std::string( argv[ 3 ] ) == "tex";
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice( nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx );
    if ( FAILED( hr ) ) { std::printf( "no device\n" ); return 2; }
    std::printf( "device: %s, feature level 0x%x\n", warp ? "WARP" : "hardware", fl );

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof( sky_constants );
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    g_dev->CreateBuffer( &bd, nullptr, &g_cb );
    g_dev->CreateVertexShader( g_postfx_vs_bytecode, sizeof( g_postfx_vs_bytecode ), nullptr, &g_vs );
    ID3D11PixelShader* ps_cube{};
    g_dev->CreatePixelShader( g_postfx_ps_sky_cube_bytecode, sizeof( g_postfx_ps_sky_cube_bytecode ), nullptr, &ps_cube );
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    g_dev->CreateSamplerState( &sd, &g_smp );
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs{};
    g_dev->CreateRasterizerState( &rd, &rs );
    g_ctx->RSSetState( rs );

    const UINT W = 640, H = 360;
    target shot = make_target( W, H );
    target big = make_target( 1920, 1080 );

    // Cubemap pro teste do modo cached.
    const UINT cube_size = 512;
    ID3D11Texture2D* cube{};
    ID3D11ShaderResourceView* cube_srv{};
    ID3D11RenderTargetView* cube_rtv[ 6 ]{};
    {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = cube_size; td.MipLevels = 1; td.ArraySize = 6;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        g_dev->CreateTexture2D( &td, nullptr, &cube );
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = td.Format; sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE; sv.TextureCube.MipLevels = 1;
        g_dev->CreateShaderResourceView( cube, &sv, &cube_srv );
        for ( UINT f = 0; f < 6; ++f )
        {
            D3D11_RENDER_TARGET_VIEW_DESC rv{};
            rv.Format = td.Format; rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            rv.Texture2DArray.FirstArraySlice = f; rv.Texture2DArray.ArraySize = 1;
            g_dev->CreateRenderTargetView( cube, &rv, &cube_rtv[ f ] );
        }
    }

    D3D11_QUERY_DESC qd{ D3D11_QUERY_TIMESTAMP, 0 };
    D3D11_QUERY_DESC qdj{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query *q0{}, *q1{}, *qj{};
    g_dev->CreateQuery( &qd, &q0 );
    g_dev->CreateQuery( &qd, &q1 );
    g_dev->CreateQuery( &qdj, &qj );

    for ( const auto& pk : sky_embedded::k_packs )
    {
        const std::string json( reinterpret_cast< const char* >( pk.json ), pk.json_size );
        const std::string hlsl( reinterpret_cast< const char* >( pk.hlsl ), pk.hlsl_size );
        const std::string id = json_field( json, "id" );
        std::string src;
        src.append( reinterpret_cast< const char* >( sky_embedded::k_common ), sizeof( sky_embedded::k_common ) - 1 );
        src.append( reinterpret_cast< const char* >( sky_embedded::k_prelude ), sizeof( sky_embedded::k_prelude ) - 1 );
        src += "\n#line 1 \"" + id + ".hlsl\"\n" + hlsl + "\n#line 1 \"sky_entry.hlsli\"\n";
        src.append( reinterpret_cast< const char* >( sky_embedded::k_entry ), sizeof( sky_embedded::k_entry ) - 1 );

        // Padrao: bytecode embutido (o que o jogo usa pros builtin); "compile" no
        // 3o argumento recompila pelo D3DCompile (caminho de pack de usuario).
        double t_live{}, t_face{};
        ID3D11PixelShader* live{};
        ID3D11PixelShader* face{};
        if ( compile_mode )
        {
            live = compile( src, ( id + ".hlsl" ).c_str( ), "amphs_ps_live", t_live );
            face = compile( src, ( id + ".hlsl" ).c_str( ), "amphs_ps_face", t_face );
            std::printf( "[%s] compile live %.1fs face %.1fs\n", id.c_str( ), t_live, t_face );
        }
        else
        {
            const auto load = [ & ]( const unsigned char* d, std::size_t n, std::size_t raw ) -> ID3D11PixelShader*
                {
                    std::vector<char> code( raw );
                    bool ok = true;
                    if ( sky_embedded::k_compressed ) ok = LZ4_decompress_safe( reinterpret_cast< const char* >( d ), code.data( ), int( n ), int( raw ) ) == int( raw );
                    else if ( n == raw ) std::memcpy( code.data( ), d, raw );
                    else ok = false;
                    if ( !ok ) { std::printf( "FAIL: lz4 %s\n", id.c_str( ) ); ++g_fail; return nullptr; }
                    ID3D11PixelShader* ps{};
                    if ( FAILED( g_dev->CreatePixelShader( code.data( ), code.size( ), nullptr, &ps ) ) ) { std::printf( "FAIL: create %s\n", id.c_str( ) ); ++g_fail; }
                    return ps;
                };
            live = load( pk.live, pk.live_size, pk.live_raw );
            face = load( pk.face, pk.face_size, pk.face_raw );
            std::printf( "[%s] builtin bytecode live %zu face %zu\n", id.c_str( ), pk.live_raw, pk.face_raw );
        }
        if ( !live || !face ) continue;

        // Quantos ceus: "Sky (0-N)" no label do 1o parametro.
        int skies = 1;
        if ( const auto p = json.find( "(0-" ); p != std::string::npos ) skies = std::atoi( json.c_str( ) + p + 3 ) + 1;
        const bool material_pack = json.find( "\"material\"" ) != std::string::npos;
        if ( material_pack && !tex_mode ) continue;   // sem ceu: so o modo tex vale

        // Modo "tex" (tools/skyshader/make_shader_materials.py): cada ceu como
        // textura de material 512x256 (amphs_ps_tex). Passo 1 mede o brilho
        // (inverte o 1-exp), passo 2 renderiza com a exposicao escolhida.
        // Saida: <out>/tex_<pack>_<n>.ppm (sRGB) + linha "TEX <pack> <n> <exposicao>".
        if ( tex_mode )
        {
            ID3D11PixelShader* tex{};
            {
                std::vector<char> code( pk.tex_raw );
                if ( LZ4_decompress_safe( reinterpret_cast< const char* >( pk.tex ), code.data( ), int( pk.tex_size ), int( pk.tex_raw ) ) == int( pk.tex_raw ) )
                    g_dev->CreatePixelShader( code.data( ), code.size( ), nullptr, &tex );
            }
            check( tex != nullptr, "tex shader" );
            if ( !tex ) continue;
            const UINT tw = 512, th = material_pack ? 512 : 256;
            target t = make_target( tw, th );
            for ( int s = 0; s < skies; ++s )
            {
                sky_constants c{};
                c.param[ 0 ] = skies > 1 ? static_cast< float >( s ) : 0.5f;
                for ( int i = 1; i < 8; ++i ) c.param[ i ] = 0.5f;
                for ( int i = 0; i < 4; ++i ) c.primary[ i ] = c.secondary[ i ] = 1.0f;
                c.frame[ 0 ] = c.frame[ 1 ] = 1024.0f; c.frame[ 2 ] = 1.0f / 1024.0f;
                c.sky[ 0 ] = 12.5f;
                c.sky[ 1 ] = 1.0f;
                c.vp[ 2 ] = 1.0f / float( tw ); c.vp[ 3 ] = 1.0f / float( th );
                c.rot0[ 0 ] = c.rot1[ 1 ] = c.rot2[ 2 ] = 1.0f;
                write_cb( c );
                draw( t.rtv, tex, tw, th );
                auto px = read( t );
                double sum = 0.0;
                for ( std::size_t i = 0; i < px.size( ); i += 4 )
                {
                    double l = 0.0;
                    const double w[ 3 ]{ 0.2126, 0.7152, 0.0722 };
                    for ( int k = 0; k < 3; ++k ) l += w[ k ] * -std::log( std::max( 1.0 - px[ i + k ], 1e-4 ) );
                    sum += l;
                }
                const double mean = sum / ( double( tw ) * th );
                // Material ja sai em 0..1: sem exposicao automatica.
                const float exposure = material_pack ? 1.0f : static_cast< float >( std::clamp( 0.55 / std::max( mean, 1e-5 ), 0.3, 40.0 ) );
                c.sky[ 1 ] = exposure;
                write_cb( c );
                draw( t.rtv, tex, tw, th );
                px = read( t );
                char path[ 512 ];
                std::snprintf( path, sizeof( path ), "%s\\tex_%s_%d.ppm", out_dir, id.c_str( ), s );
                FILE* f = std::fopen( path, "wb" );
                if ( f )
                {
                    std::fprintf( f, "P6\n%u %u\n255\n", tw, th );
                    for ( std::size_t i = 0; i < px.size( ); i += 4 )
                        for ( int k = 0; k < 3; ++k )
                        {
                            float v = std::clamp( px[ i + k ], 0.0f, 1.0f );
                            v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow( v, 1.0f / 2.4f ) - 0.055f;
                            std::fputc( static_cast< int >( v * 255.0f + 0.5f ), f );
                        }
                    std::fclose( f );
                }
                std::printf( "TEX %s %d %.4f\n", id.c_str( ), s, exposure );
            }
            tex->Release( );
            continue;
        }

        for ( int s = 0; s < skies; ++s )
        {
            sky_constants c{};
            c.param[ 0 ] = static_cast< float >( s );
            for ( int i = 1; i < 8; ++i ) c.param[ i ] = 0.5f;
            const float pri[ 3 ]{ 0.155f, 0.352f, 1.0f }, sec[ 3 ]{ 1.0f, 0.223f, 0.578f };
            for ( int i = 0; i < 3; ++i ) { c.primary[ i ] = pri[ i ]; c.secondary[ i ] = sec[ i ]; }
            c.primary[ 3 ] = c.secondary[ 3 ] = 1.0f;
            c.frame[ 0 ] = c.frame[ 1 ] = 1024.0f; c.frame[ 2 ] = 1.0f / 1024.0f;
            c.sky[ 0 ] = 12.5f;   // tempo
            c.sky[ 1 ] = 1.0f;    // brilho
            c.rot0[ 0 ] = 1.0f; c.rot1[ 1 ] = 1.0f; c.rot2[ 2 ] = 1.0f;
            float m[ 4 ][ 4 ]{};
            make_matrix( m, 20.0f, 30.0f, 100.0f, 16.0f / 9.0f );
            check( camera_rays( c, m ), "camera rays" );

            // Retrato.
            c.vp[ 2 ] = 1.0f / W; c.vp[ 3 ] = 1.0f / H;
            write_cb( c );
            draw( shot.rtv, live, W, H );
            const auto img = read( shot );
            double sum = 0.0, nan = 0.0;
            for ( std::size_t i = 0; i < img.size( ); i += 4 )
            {
                const float l = 0.2126f * img[ i ] + 0.7152f * img[ i + 1 ] + 0.0722f * img[ i + 2 ];
                if ( !std::isfinite( l ) ) nan += 1.0; else sum += l;
            }
            const double mean = sum / ( W * H );
            char path[ 512 ];
            std::snprintf( path, sizeof( path ), "%s\\%s_%d.ppm", out_dir, id.c_str( ), s );
            // Exposicao automatica so pro retrato (cada pack tem uma escala).
            const float exposure = mean > 1e-6 ? static_cast< float >( 0.18 / mean ) : 1.0f;
            write_ppm( path, img, W, H, std::clamp( exposure, 0.05f, 200.0f ) );
            check( nan == 0.0, "nan/inf in output" );

            // Cubemap -> amostragem: mesma imagem que o realtime?
            sky_constants cf = c;
            cf.face[ 1 ] = 1.0f / cube_size;
            for ( int f = 0; f < 6; ++f )
            {
                cf.face[ 0 ] = static_cast< float >( f );
                write_cb( cf );
                draw( cube_rtv[ f ], face, cube_size, cube_size );
            }
            write_cb( c );
            draw( shot.rtv, ps_cube, W, H, cube_srv );
            const auto img2 = read( shot );
            double diff = 0.0;
            for ( std::size_t i = 0; i < img.size( ); i += 4 )
            {
                const float a = 0.2126f * img[ i ] + 0.7152f * img[ i + 1 ] + 0.0722f * img[ i + 2 ];
                const float b = 0.2126f * img2[ i ] + 0.7152f * img2[ i + 1 ] + 0.0722f * img2[ i + 2 ];
                if ( std::isfinite( a ) && std::isfinite( b ) ) diff += std::fabs( a - b );
            }
            const double rel = diff / std::max( sum, 1e-9 );
            std::snprintf( path, sizeof( path ), "%s\\%s_%d_cube.ppm", out_dir, id.c_str( ), s );
            write_ppm( path, img2, W, H, std::clamp( exposure, 0.05f, 200.0f ) );

            // GPU ms em 1080p (pior caso: tela inteira de ceu).
            double gpu_ms = -1.0;
            if ( !warp )
            {
                c.vp[ 2 ] = 1.0f / 1920.0f; c.vp[ 3 ] = 1.0f / 1080.0f;
                write_cb( c );
                draw( big.rtv, live, 1920, 1080 );   // aquece
                g_ctx->Begin( qj );
                g_ctx->End( q0 );
                for ( int k = 0; k < 5; ++k ) draw( big.rtv, live, 1920, 1080 );
                g_ctx->End( q1 );
                g_ctx->End( qj );
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
                while ( g_ctx->GetData( qj, &dj, sizeof( dj ), 0 ) == S_FALSE ) Sleep( 1 );
                UINT64 a{}, b{};
                while ( g_ctx->GetData( q0, &a, sizeof( a ), 0 ) == S_FALSE ) Sleep( 1 );
                while ( g_ctx->GetData( q1, &b, sizeof( b ), 0 ) == S_FALSE ) Sleep( 1 );
                if ( !dj.Disjoint && dj.Frequency ) gpu_ms = double( b - a ) / double( dj.Frequency ) * 1000.0 / 5.0;
            }
            std::printf( "[%s] sky %d: mean %.4f  cube-vs-live %.1f%%  1080p full-sky %.2f ms\n", id.c_str( ), s, mean, rel * 100.0, gpu_ms );
            check( mean > 1e-5, "black output" );
            // Ceu escuro e esparso (estrela fina) muda com a resolucao do cubemap:
            // erro relativo alto com erro absoluto minusculo. Orientacao errada da
            // erro grande nos dois.
            check( rel < 0.25 || diff / ( W * H ) < 0.01, "cubemap differs from realtime (face orientation?)" );
        }
        live->Release( );
        face->Release( );
    }
    std::printf( g_fail ? "FAILED (%d)\n" : "OK\n", g_fail );
    return g_fail ? 1 : 0;
}
