// skyrender — renderiza um shader estilo ShaderToy em quadros equiretangulares
// 2:1, prontos para o pipeline que ja existe:
//
//     skyrender  ->  <set>_f01.png ...  ->  .vmat (sky.vfx)  ->  resourcecompiler
//     ->  .vtex_c em game/csgo/materials/skybox/anim/  ->  ceu animado do amphs
//
// Nao substitui nada do cheat: so gera arte melhor para o mecanismo de flipbook
// que ja funciona. Headless (sem janela, sem swapchain).
//
// Uso:
//   skyrender.exe -shader nebula.hlsl -set anim_nebula2 -frames 120 -w 2048
//   skyrender.exe -shader x.hlsl -set s -frames 60 -hdr      (Radiance .hdr, HDR real)
//
// O nome de saida segue o que o discover_anim_skyboxes espera: <set>_f<NN>.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#pragma comment( lib, "d3d11.lib" )
#pragma comment( lib, "d3dcompiler.lib" )
#pragma comment( lib, "windowscodecs.lib" )
#pragma comment( lib, "ole32.lib" )

namespace {

    template <typename T> void safe_release( T*& p ) { if ( p ) { p->Release( ); p = nullptr; } }

    constexpr const char* k_vs =
        "struct VSOut{float4 pos:SV_POSITION;float2 uv:TEXCOORD0;};"
        "VSOut main(uint id:SV_VertexID){VSOut o;o.uv=float2((id<<1)&2,id&2);"
        "o.pos=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);return o;}";

    // Prelude do BAKE. Difere do prelude em runtime num ponto essencial: aqui a
    // direcao vem da PROJECAO EQUIRETANGULAR do pixel, nao da camera — estamos
    // gerando a esfera inteira de uma vez, nao uma vista.
    //
    // Convencao Z-up (Source): z = cima. Se o ceu sair de lado ou de cabeca para
    // baixo no jogo, o ajuste e aqui, nao no shader de arte.
    constexpr const char* k_prelude =
        "cbuffer BakeCB:register(b0){float4 g_time_loop_res;float4 g_frame_count;};\n"
        "#define vec2 float2\n"
        "#define vec3 float3\n"
        "#define vec4 float4\n"
        "#define ivec2 int2\n"
        "#define ivec3 int3\n"
        "#define ivec4 int4\n"
        "#define bvec2 bool2\n"
        "#define bvec3 bool3\n"
        "#define mat2 float2x2\n"
        "#define mat3 float3x3\n"
        "#define mat4 float4x4\n"
        "#define fract frac\n"
        "#define mix lerp\n"
        "#define mod(x,y) ((x)-(y)*floor((x)/(y)))\n"
        "#define inversesqrt rsqrt\n"
        "static float  iTime       = g_time_loop_res.x;\n"
        // iLoop vai de 0 a 1 ao longo do set. Use ele (e nao iTime) para animar:
        // sin(6.2831853*iLoop) fecha o ciclo exatamente, entao o flipbook nao da
        // solavanco ao voltar do ultimo quadro para o primeiro.
        "static float  iLoop       = g_time_loop_res.y;\n"
        "static float3 iResolution = float3(g_time_loop_res.z, g_time_loop_res.w, 1.0);\n"
        "static float  iFrameCount = g_frame_count.x;\n"
        "static float  iFrame      = g_frame_count.y;\n"
        "static float4 iMouse      = float4(0,0,0,0);\n"
        "#define TAU 6.28318530718\n"
        "#define PI  3.14159265359\n"
        // Direcao no mundo para uma UV equiretangular. u -> longitude, v -> latitude.
        "float3 skyDir(float2 uv){"
        "float lon = (uv.x * 2.0 - 1.0) * PI;"
        "float lat = (0.5 - uv.y) * PI;"
        "float cl = cos(lat);"
        "return float3(cl*cos(lon), cl*sin(lon), sin(lat));}\n"
        "float3 skyDirFrag(float2 fragCoord){"
        "return skyDir(float2(fragCoord.x/g_time_loop_res.z, 1.0 - fragCoord.y/g_time_loop_res.w));}\n"
        "#line 1\n";

    constexpr const char* k_epilogue =
        "\nfloat4 bake_main(float4 pos:SV_POSITION,float2 uv:TEXCOORD0):SV_Target{"
        "float4 col=float4(0,0,0,1);"
        "mainImage(col, float2(uv.x, 1.0-uv.y) * g_time_loop_res.zw);"
        "return float4(max(col.rgb,0.0),1.0);}\n";

    struct bake_cb
    {
        float time{};
        float loop{};
        float res_x{};
        float res_y{};
        float frame_count{};
        float frame{};
        float pad0{};
        float pad1{};
    };

    // Radiance .hdr (RGBE). 30 linhas e nenhuma dependencia — permite HDR real
    // sem arrastar OpenEXR so para isto.
    bool write_hdr( const std::wstring& path, int w, int h, const std::vector<float>& rgba )
    {
        FILE* f{};
        if ( _wfopen_s( &f, path.c_str( ), L"wb" ) != 0 || !f ) return false;

        std::fprintf( f, "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n", h, w );

        std::vector<unsigned char> row( static_cast<size_t>( w ) * 4 );
        for ( int y = 0; y < h; ++y )
        {
            for ( int x = 0; x < w; ++x )
            {
                const size_t i = ( static_cast<size_t>( y ) * w + x ) * 4;
                const float r = rgba[ i ], g = rgba[ i + 1 ], b = rgba[ i + 2 ];
                const float m = std::max( r, std::max( g, b ) );

                unsigned char* px = &row[ static_cast<size_t>( x ) * 4 ];
                if ( m < 1e-32f )
                {
                    px[ 0 ] = px[ 1 ] = px[ 2 ] = px[ 3 ] = 0;
                    continue;
                }
                int e{};
                const float n = std::frexp( m, &e ) * 256.0f / m;
                px[ 0 ] = static_cast<unsigned char>( std::clamp( r * n, 0.0f, 255.0f ) );
                px[ 1 ] = static_cast<unsigned char>( std::clamp( g * n, 0.0f, 255.0f ) );
                px[ 2 ] = static_cast<unsigned char>( std::clamp( b * n, 0.0f, 255.0f ) );
                px[ 3 ] = static_cast<unsigned char>( e + 128 );
            }
            std::fwrite( row.data( ), 1, row.size( ), f );
        }
        std::fclose( f );
        return true;
    }

    float linear_to_srgb( float c )
    {
        c = std::clamp( c, 0.0f, 1.0f );
        return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow( c, 1.0f / 2.4f ) - 0.055f;
    }

    bool write_png( IWICImagingFactory* wic, const std::wstring& path,
                    int w, int h, const std::vector<float>& rgba )
    {
        // 8 bits com codificacao sRGB: e o que o resourcecompiler espera de um
        // panorama LDR. Para preservar faixa alta use -hdr.
        // Ordem BGRA, que e o unico layout de 32 bits que o encoder PNG do WIC
        // aceita. A fonte continua sendo RGBA float vinda da GPU.
        std::vector<unsigned char> bytes( static_cast<size_t>( w ) * h * 4 );
        for ( size_t i = 0, n = static_cast<size_t>( w ) * h; i < n; ++i )
        {
            bytes[ i * 4 + 0 ] = static_cast<unsigned char>( linear_to_srgb( rgba[ i * 4 + 2 ] ) * 255.0f + 0.5f ); // B
            bytes[ i * 4 + 1 ] = static_cast<unsigned char>( linear_to_srgb( rgba[ i * 4 + 1 ] ) * 255.0f + 0.5f ); // G
            bytes[ i * 4 + 2 ] = static_cast<unsigned char>( linear_to_srgb( rgba[ i * 4 + 0 ] ) * 255.0f + 0.5f ); // R
            bytes[ i * 4 + 3 ] = 255;                                                                              // A
        }

        IWICStream* stream{};
        IWICBitmapEncoder* encoder{};
        IWICBitmapFrameEncode* frame{};
        bool ok = false;

        if ( SUCCEEDED( wic->CreateStream( &stream ) ) &&
             SUCCEEDED( stream->InitializeFromFilename( path.c_str( ), GENERIC_WRITE ) ) &&
             SUCCEEDED( wic->CreateEncoder( GUID_ContainerFormatPng, nullptr, &encoder ) ) &&
             SUCCEEDED( encoder->Initialize( stream, WICBitmapEncoderNoCache ) ) &&
             SUCCEEDED( encoder->CreateNewFrame( &frame, nullptr ) ) &&
             SUCCEEDED( frame->Initialize( nullptr ) ) &&
             SUCCEEDED( frame->SetSize( w, h ) ) )
        {
            // SetPixelFormat e IN/OUT. O encoder PNG do WIC nao aceita
            // 32bppRGBA: ele devolve 32bppBGRA e segue em frente. Pedir RGBA e
            // ignorar o retorno fazia os bytes serem lidos como BGRA, ou seja
            // R e B TROCADOS — todo azul virava laranja e vice-versa. Pedimos
            // BGRA direto e conferimos o que voltou.
            WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
            if ( SUCCEEDED( frame->SetPixelFormat( &fmt ) ) &&
                 IsEqualGUID( fmt, GUID_WICPixelFormat32bppBGRA ) &&
                 SUCCEEDED( frame->WritePixels( h, w * 4,
                                                static_cast<UINT>( bytes.size( ) ), bytes.data( ) ) ) &&
                 SUCCEEDED( frame->Commit( ) ) && SUCCEEDED( encoder->Commit( ) ) )
            {
                ok = true;
            }
        }

        safe_release( frame );
        safe_release( encoder );
        safe_release( stream );
        return ok;
    }

    std::wstring widen( const std::string& s )
    {
        if ( s.empty( ) ) return {};
        const int n = MultiByteToWideChar( CP_UTF8, 0, s.c_str( ), -1, nullptr, 0 );
        std::wstring out( static_cast<size_t>( n ), L'\0' );
        MultiByteToWideChar( CP_UTF8, 0, s.c_str( ), -1, out.data( ), n );
        if ( !out.empty( ) && out.back( ) == L'\0' ) out.pop_back( );
        return out;
    }

} // namespace

int main( int argc, char** argv )
{
    std::string shader_file, post_file, set_name = "anim_custom", out_dir = ".";
    int frames = 120, width = 2048, fps = 30;
    // Indice do primeiro quadro e largura do contador. Os sets ja existentes no
    // jogo usam f000..fNNN (3 digitos a partir de zero); o parser aceita 1 a 4
    // digitos e qualquer inicio, mas manter a convencao evita confusao.
    int start = 0, digits = 0;
    bool hdr = false;

    for ( int i = 1; i < argc; ++i )
    {
        const std::string a = argv[ i ];
        const auto next = [ & ]( ) { return i + 1 < argc ? argv[ ++i ] : ""; };
        if ( a == "-shader" )      shader_file = next( );
        else if ( a == "-post" )   post_file = next( );
        else if ( a == "-set" )    set_name = next( );
        else if ( a == "-out" )    out_dir = next( );
        else if ( a == "-frames" ) frames = std::atoi( next( ) );
        else if ( a == "-w" )      width = std::atoi( next( ) );
        else if ( a == "-fps" )    fps = std::atoi( next( ) );
        else if ( a == "-start" )  start = std::atoi( next( ) );
        else if ( a == "-digits" ) digits = std::atoi( next( ) );
        else if ( a == "-hdr" )    hdr = true;
        else { std::printf( "[!] argumento desconhecido: %s\n", a.c_str( ) ); return 1; }
    }

    if ( shader_file.empty( ) )
    {
        std::printf( "uso: skyrender -shader <arquivo.hlsl> [-set anim_nome] [-out dir]\n"
                     "                [-frames 120] [-w 2048] [-fps 30] [-hdr] [-post file.hlsl]\n"
                     "\nsaida: <out>/<set>_f01.png ... (equiretangular 2:1, w x w/2)\n" );
        return 1;
    }

    frames = std::clamp( frames, 1, 9999 );
    width = std::clamp( width, 64, 8192 );
    const int height = width / 2;

    std::ifstream in( shader_file, std::ios::binary );
    if ( !in ) { std::printf( "[!] nao abriu o shader: %s\n", shader_file.c_str( ) ); return 1; }
    std::ostringstream body_stream;
    body_stream << in.rdbuf( );
    std::string body_text = body_stream.str( );

    // Descarta BOM de UTF-8. Notepad e varios editores no Windows salvam com
    // BOM por padrao, e o D3DCompile responde com "Illegal character in shader
    // file" apontando para a linha 1 — mensagem que nao ajuda em nada.
    if ( body_text.size( ) >= 3 &&
         static_cast<unsigned char>( body_text[ 0 ] ) == 0xEF &&
         static_cast<unsigned char>( body_text[ 1 ] ) == 0xBB &&
         static_cast<unsigned char>( body_text[ 2 ] ) == 0xBF )
    {
        body_text.erase( 0, 3 );
    }

    const std::string source = std::string( k_prelude ) + body_text + k_epilogue;

    ID3D11Device* device{};
    ID3D11DeviceContext* ctx{};
    D3D_FEATURE_LEVEL level{};
    if ( FAILED( D3D11CreateDevice( nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                    D3D11_SDK_VERSION, &device, &level, &ctx ) ) )
    {
        std::printf( "[!] D3D11CreateDevice falhou\n" );
        return 1;
    }

    ID3DBlob* blob{}; ID3DBlob* err{};
    if ( FAILED( D3DCompile( k_vs, std::strlen( k_vs ), nullptr, nullptr, nullptr,
                             "main", "vs_5_0", 0, 0, &blob, &err ) ) )
    {
        std::printf( "[!] VS interno falhou\n" ); return 1;
    }
    ID3D11VertexShader* vs{};
    device->CreateVertexShader( blob->GetBufferPointer( ), blob->GetBufferSize( ), nullptr, &vs );
    safe_release( blob ); safe_release( err );

    if ( FAILED( D3DCompile( source.c_str( ), source.size( ), shader_file.c_str( ), nullptr, nullptr,
                             "bake_main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err ) ) )
    {
        std::printf( "[!] erro de compilacao (linhas relativas ao SEU arquivo):\n%s\n",
                     err ? static_cast<const char*>( err->GetBufferPointer( ) ) : "sem mensagem" );
        return 1;
    }
    safe_release( err );
    ID3D11PixelShader* ps{};
    device->CreatePixelShader( blob->GetBufferPointer( ), blob->GetBufferSize( ), nullptr, &ps );
    safe_release( blob );

    // Optional offline HDR post pass. Existing single-pass shaders are unchanged.
    ID3D11PixelShader* post_ps{};
    if ( !post_file.empty( ) )
    {
        std::ifstream post_in( post_file, std::ios::binary );
        if ( !post_in ) { std::printf( "[!] nao abriu post: %s\n", post_file.c_str( ) ); return 1; }
        std::ostringstream post_body;
        post_body << post_in.rdbuf( );
        auto post_text = post_body.str( );
        if ( post_text.compare( 0, 3, "\xEF\xBB\xBF" ) == 0 ) post_text.erase( 0, 3 );
        const auto post_source = std::string( k_prelude ) + post_text + k_epilogue;
        if ( FAILED( D3DCompile( post_source.c_str( ), post_source.size( ), post_file.c_str( ), nullptr, nullptr,
                                "bake_main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err ) ) )
        {
            std::printf( "[!] erro no post:\n%s\n", err ? static_cast<const char*>( err->GetBufferPointer( ) ) : "sem mensagem" );
            return 1;
        }
        const auto post_result = device->CreatePixelShader( blob->GetBufferPointer( ), blob->GetBufferSize( ), nullptr, &post_ps );
        safe_release( blob ); safe_release( err );
        if ( FAILED( post_result ) ) { std::printf( "[!] CreatePixelShader post falhou\n" ); return 1; }
    }

    // Float completo: o bake e offline, precisao importa mais que memoria.
    D3D11_TEXTURE2D_DESC td{};
    td.Width = width; td.Height = height; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* rt{};
    if ( FAILED( device->CreateTexture2D( &td, nullptr, &rt ) ) )
    {
        std::printf( "[!] CreateTexture2D falhou (%dx%d)\n", width, height ); return 1;
    }
    ID3D11RenderTargetView* rtv{};
    device->CreateRenderTargetView( rt, nullptr, &rtv );

    ID3D11Texture2D* scene_rt{};
    ID3D11RenderTargetView* scene_rtv{};
    ID3D11ShaderResourceView* scene_srv{};
    ID3D11SamplerState* scene_sampler{};
    if ( post_ps )
    {
        auto scene_desc = td;
        scene_desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        scene_desc.MipLevels = 0;
        scene_desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
        scene_desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        UINT support{};
        if ( FAILED( device->CheckFormatSupport( scene_desc.Format, &support ) ) ||
             !( support & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN ) ||
             FAILED( device->CreateTexture2D( &scene_desc, nullptr, &scene_rt ) ) ||
             FAILED( device->CreateRenderTargetView( scene_rt, nullptr, &scene_rtv ) ) ||
             FAILED( device->CreateShaderResourceView( scene_rt, nullptr, &scene_srv ) ) )
        { std::printf( "[!] HDR/mip resources indisponiveis\n" ); return 1; }
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        if ( FAILED( device->CreateSamplerState( &sampler, &scene_sampler ) ) )
        { std::printf( "[!] sampler post falhou\n" ); return 1; }
    }

    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging{};
    device->CreateTexture2D( &td, nullptr, &staging );

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof( bake_cb );
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Buffer* cb{};
    device->CreateBuffer( &cbd, nullptr, &cb );

    CoInitializeEx( nullptr, COINIT_MULTITHREADED );
    IWICImagingFactory* wic{};
    CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                      IID_PPV_ARGS( &wic ) );

    CreateDirectoryW( widen( out_dir ).c_str( ), nullptr );

    if ( digits <= 0 ) digits = ( start + frames ) > 1000 ? 4 : ( ( start + frames ) > 100 ? 3 : 2 );
    std::printf( "[*] %d quadros  %dx%d  set '%s'  %s\n",
                 frames, width, height, set_name.c_str( ), hdr ? "hdr" : "png" );

    std::vector<float> pixels( static_cast<size_t>( width ) * height * 4 );

    for ( int f = 0; f < frames; ++f )
    {
        bake_cb data{};
        data.time = static_cast<float>( f ) / static_cast<float>( fps ? fps : 30 );
        data.loop = static_cast<float>( f ) / static_cast<float>( frames );
        data.res_x = static_cast<float>( width );
        data.res_y = static_cast<float>( height );
        data.frame_count = static_cast<float>( frames );
        data.frame = static_cast<float>( f );

        D3D11_MAPPED_SUBRESOURCE m{};
        if ( SUCCEEDED( ctx->Map( cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m ) ) )
        {
            std::memcpy( m.pData, &data, sizeof( data ) );
            ctx->Unmap( cb, 0 );
        }

        D3D11_VIEWPORT vp{};
        vp.Width = static_cast<float>( width );
        vp.Height = static_cast<float>( height );
        vp.MaxDepth = 1.0f;
        ctx->RSSetViewports( 1, &vp );
        ID3D11ShaderResourceView* no_srv = nullptr;
        ctx->PSSetShaderResources( 0, 1, &no_srv );
        auto first_rtv = post_ps ? scene_rtv : rtv;
        ctx->OMSetRenderTargets( 1, &first_rtv, nullptr );
        ctx->IASetInputLayout( nullptr );
        ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
        ctx->VSSetShader( vs, nullptr, 0 );
        ctx->PSSetShader( ps, nullptr, 0 );
        ctx->PSSetConstantBuffers( 0, 1, &cb );
        ctx->Draw( 3, 0 );

        if ( post_ps )
        {
            ctx->OMSetRenderTargets( 0, nullptr, nullptr );
            ctx->GenerateMips( scene_srv );
            ctx->OMSetRenderTargets( 1, &rtv, nullptr );
            ctx->PSSetShaderResources( 0, 1, &scene_srv );
            ctx->PSSetSamplers( 0, 1, &scene_sampler );
            ctx->PSSetShader( post_ps, nullptr, 0 );
            ctx->Draw( 3, 0 );
            ctx->PSSetShaderResources( 0, 1, &no_srv );
        }

        ctx->CopyResource( staging, rt );
        if ( FAILED( ctx->Map( staging, 0, D3D11_MAP_READ, 0, &m ) ) )
        {
            std::printf( "[!] Map do staging falhou no quadro %d\n", f ); return 1;
        }
        for ( int y = 0; y < height; ++y )
        {
            std::memcpy( &pixels[ static_cast<size_t>( y ) * width * 4 ],
                         static_cast<const unsigned char*>( m.pData ) + static_cast<size_t>( y ) * m.RowPitch,
                         static_cast<size_t>( width ) * 4 * sizeof( float ) );
        }
        ctx->Unmap( staging, 0 );

        char name[ 512 ];
        std::snprintf( name, sizeof( name ), "%s/%s_f%0*d.%s",
                       out_dir.c_str( ), set_name.c_str( ), digits, start + f, hdr ? "hdr" : "png" );
        const auto wname = widen( name );

        const bool ok = hdr ? write_hdr( wname, width, height, pixels )
                            : write_png( wic, wname, width, height, pixels );
        if ( !ok ) { std::printf( "[!] falhou ao gravar %s\n", name ); return 1; }

        if ( ( f + 1 ) % 10 == 0 || f + 1 == frames )
        {
            std::printf( "\r[*] %d/%d", f + 1, frames );
            std::fflush( stdout );
        }
    }

    std::printf( "\n[+] pronto: %s/%s_f%0*d..%d\n", out_dir.c_str( ), set_name.c_str( ),
                 digits, start, start + frames - 1 );

    ctx->ClearState( );
    safe_release( scene_sampler ); safe_release( scene_srv );
    safe_release( scene_rtv ); safe_release( scene_rt ); safe_release( post_ps );
    safe_release( cb ); safe_release( staging ); safe_release( rtv ); safe_release( rt );
    safe_release( ps ); safe_release( vs ); safe_release( ctx ); safe_release( device );
    safe_release( wic );
    CoUninitialize( );
    return 0;
}
