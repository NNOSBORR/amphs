// WARP: captura de profundidade (postfx_depth.cpp de producao incluido como
// texto) + resolve linear + modelo do viewport/calibracao + copia pre-HUD +
// hud_mask. Snow/puddles de tela foram retirados (viraram material no mundo,
// surface_weather.cpp): aqui so a fundacao que o SSAO usa.
// Sala sintetica (chao z=0, 4 paredes, ceu) com viewmodel e HUD; o frame do
// motor chama os mesmos pontos que os hooks chamam (OM, clear, viewport,
// draw, copy/resolve). Composicoes:
//   tonemap  : bind do backbuffer + draw da cena nele, HUD por cima
//   copy     : CopyResource(cena -> backbuffer), HUD com draws por cima
//   composite: cena + HUD numa RT propria, copiada no backbuffer
//   unhooked : copia sem hook (sem referencia pre-HUD possivel)
//   cs2      : sequencia do dump real (10-06 22:14): RT final MSAA 4x TYPELESS,
//              tonemap, RT auxiliar, passe de tela inteira, Panorama composto
//              com o DSV da cena ligado, resolve no backbuffer.
#define AMPHS_POSTFX_DEPTH_TEST
// Vista de debug interna 3 (hud mask): e' como o teste enxerga o hud_mask.
#define AMPHS_DEPTH_DEBUG_VIEW 3
#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <core/features/world/weather_types.hpp>
#include <iostream>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace settings {
    template<class T> struct val { T value{}; };
    struct bools_n { bool values[ world_weather::effects.size( ) ]{}; };
    struct { struct {
        val<bool> enabled, selection_initialized, rain_droplets;
        bools_n effects;
        val<world_weather::type> type{ world_weather::type::snow };
        val<bool> snow_cover, snow_cover_auto;
        val<float> snow_cover_amount{ .6f };
        val<xdraw::color> snow_cover_color{ { 240, 245, 255, 255 } };
        val<float> snow_cover_sparkle{ .5f }, snow_cover_noise_scale{ 1.f };
        val<bool> puddles, puddles_auto, snow_on_objects;
        val<float> puddles_amount{ .3f }, puddles_reflection{ .5f }, puddles_ripple{ .6f };
        val<float> rain_ripples{ 1.f };
    } m_weather; } g_world;
}
namespace systems {
    struct mat { float m[ 4 ][ 4 ]{}; const float* operator[]( int i ) const { return m[ i ]; } };
    struct view_mock { bool cam{ true }; mat mtx{}; bool has_camera( ) const { return cam; } mat matrix( ) const { return mtx; } };
    inline view_mock g_view{};
}
#include "../project/core/features/world/impl/postfx_depth.cpp"
#include "../project/core/features/world/impl/scene_layers_walk.hpp"

using Microsoft::WRL::ComPtr;
namespace pd = features::world::postfx_depth;

static int g_failures = 0;
static void require( bool ok, const char* msg )
{
    if ( !ok ) { std::cerr << "FAIL: " << msg << '\n'; ++g_failures; }
}

constexpr int W = 640, H = 360;
struct v3 { double x, y, z; };
static v3 operator+( v3 a, v3 b ) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
static v3 operator*( v3 a, double s ) { return { a.x * s, a.y * s, a.z * s }; }
static double dot( v3 a, v3 b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr double k_pi = 3.14159265358979;

// Camera estilo Source: pitch positivo = olhando pra baixo; X frente, Y esquerda, Z cima.
struct camera
{
    v3 eye{ 100, -50, 64 };
    double yaw{}, pitch{ 15 };
    v3 fwd( ) const { const double p = pitch * k_pi / 180, y = yaw * k_pi / 180; return { std::cos( p ) * std::cos( y ), std::cos( p ) * std::sin( y ), -std::sin( p ) }; }
    v3 right( ) const { const double y = yaw * k_pi / 180; return { std::sin( y ), -std::cos( y ), 0 }; }
    v3 up( ) const { const double p = pitch * k_pi / 180, y = yaw * k_pi / 180; return { std::sin( p ) * std::cos( y ), std::sin( p ) * std::sin( y ), std::cos( p ) }; }
};
const double k_p00 = 1.0, k_p11 = 16.0 / 9.0, k_far_matrix = 25737.0;
static double g_near = 6.5;   // o CS2 alterna 6.5 <-> 7.0

enum class hit { sky, floor, wall, viewmodel, prop_top, prop_side };
// Prop (caixa) com topo acima do chao, pra neve em objetos.
static bool g_with_box = false;
constexpr double k_box_x0 = 300, k_box_x1 = 360, k_box_y0 = -80, k_box_y1 = -20, k_box_top = 40;
struct sample { hit kind; double z; int wall; };

static sample trace_pixel( const camera& cam, int px, int py, bool viewmodel )
{
    if ( viewmodel && px >= 470 && py >= 260 ) return { hit::viewmodel, 15.0, -1 };
    const double nx = ( px + 0.5 ) / W * 2.0 - 1.0, ny = 1.0 - ( py + 0.5 ) / H * 2.0;
    const v3 d = cam.fwd( ) + cam.right( ) * ( nx / k_p00 ) + cam.up( ) * ( ny / k_p11 );
    double best = 1e30; hit kind = hit::sky; int wall = -1;
    if ( d.z < 0 )
    {
        const double t = -cam.eye.z / d.z; const v3 p = cam.eye + d * t;
        if ( std::fabs( p.x ) < 800 && std::fabs( p.y ) < 800 && t < best ) { best = t; kind = hit::floor; }
    }
    const double planes[ 4 ]{ 800, -800, 800, -800 };
    for ( int i = 0; i < 4; ++i )
    {
        const bool along_x = i < 2;
        const double dc = along_x ? d.x : d.y, ec = along_x ? cam.eye.x : cam.eye.y;
        if ( std::fabs( dc ) < 1e-9 ) continue;
        const double t = ( planes[ i ] - ec ) / dc;
        if ( t <= 0 ) continue;
        const v3 p = cam.eye + d * t;
        const double other = along_x ? p.y : p.x;
        if ( std::fabs( other ) <= 800 && p.z >= 0 && p.z <= 300 && t < best ) { best = t; kind = hit::wall; wall = i; }
    }
    if ( g_with_box )
    {
        // Slab test na caixa.
        double t0 = 0, t1 = 1e30; int axis = -1;
        const double o[ 3 ]{ cam.eye.x, cam.eye.y, cam.eye.z }, dv[ 3 ]{ d.x, d.y, d.z };
        const double lo[ 3 ]{ k_box_x0, k_box_y0, 0 }, hi[ 3 ]{ k_box_x1, k_box_y1, k_box_top };
        bool hitbox = true;
        for ( int a = 0; a < 3 && hitbox; ++a )
        {
            if ( std::fabs( dv[ a ] ) < 1e-12 ) { hitbox = o[ a ] >= lo[ a ] && o[ a ] <= hi[ a ]; continue; }
            double ta = ( lo[ a ] - o[ a ] ) / dv[ a ], tb = ( hi[ a ] - o[ a ] ) / dv[ a ];
            if ( ta > tb ) std::swap( ta, tb );
            if ( ta > t0 ) { t0 = ta; axis = a; }
            t1 = std::min( t1, tb );
            hitbox = t0 <= t1;
        }
        if ( hitbox && t0 > 0 && t0 < best ) { best = t0; kind = axis == 2 ? hit::prop_top : hit::prop_side; wall = 10 + axis; }
    }
    return { kind, kind == hit::sky ? 0.0 : best, wall };
}

static systems::mat camera_matrix( const camera& cam )
{
    systems::mat m{};
    const double n = g_near, f = k_far_matrix;
    const double a = f / ( f - n ), b = -n * f / ( f - n );
    const auto row = [ & ]( int r, v3 axis, double s, double extra )
        {
            m.m[ r ][ 0 ] = float( axis.x * s ); m.m[ r ][ 1 ] = float( axis.y * s ); m.m[ r ][ 2 ] = float( axis.z * s );
            m.m[ r ][ 3 ] = float( -dot( axis, cam.eye ) * s + extra );
        };
    row( 0, cam.right( ), k_p00, 0 );
    row( 1, cam.up( ), k_p11, 0 );
    row( 2, cam.fwd( ), a, b );
    row( 3, cam.fwd( ), 1, 0 );
    return m;
}

// max_depth < 1 = viewport do 3D com MaxDepth comprimido (o CS2 usa 0.95).
struct depth_mode { bool reversed; DXGI_FORMAT tex, dsv; UINT samples; double far_true; double max_depth = 1.0; };
enum class compose { tonemap, copy, composite, unhooked, cs2, hdr };
// hdr: RT HDR MSAA da cena + DSV da cena; opaco (escrita de depth), particula
// translucida (blend, sem escrita), resolve + tonemap no backbuffer, HUD.

int main( )
{
    HWND window = CreateWindowExW( 0, L"STATIC", L"postfx depth fixture", WS_OVERLAPPED, 0, 0, W, H, nullptr, nullptr, GetModuleHandleW( nullptr ), nullptr );
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferDesc.Width = W; sd.BufferDesc.Height = H; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 1;
    sd.OutputWindow = window; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> ctx; ComPtr<IDXGISwapChain> swap;
    if ( FAILED( D3D11CreateDeviceAndSwapChain( nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                                &sd, &swap, &device, nullptr, &ctx ) ) ) { std::cerr << "WARP\n"; return 1; }
    ComPtr<ID3D11Texture2D> bb; swap->GetBuffer( 0, IID_PPV_ARGS( &bb ) );
    ComPtr<ID3D11RenderTargetView> bb_rtv; device->CreateRenderTargetView( bb.Get( ), nullptr, &bb_rtv );
    D3D11_TEXTURE2D_DESC cd{}; bb->GetDesc( &cd );

    // ── shaders do fixture ──
    const char* src = R"(
        Texture2D<float> want : register(t0);
        Texture2D color : register(t0);
        float4 vs(uint id : SV_VertexID) : SV_POSITION { float2 uv = float2((id << 1) & 2, id & 2); return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); }
        float ps_depth(float4 pos : SV_POSITION) : SV_Depth { float d = want.Load(int3(pos.xy, 0)); if (d < 0) discard; return d; }
        float4 ps_blit(float4 pos : SV_POSITION) : SV_Target { return color.Load(int3(pos.xy, 0)); }
        cbuffer Solid : register(b0) { float4 solid; };
        float4 ps_solid(float4 pos : SV_POSITION) : SV_Target { return solid; })";
    const auto compile = [ & ]( const char* entry, const char* target ) -> ComPtr<ID3DBlob>
        {
            ComPtr<ID3DBlob> blob, err;
            if ( FAILED( D3DCompile( src, std::strlen( src ), nullptr, nullptr, nullptr, entry, target, 0, 0, &blob, &err ) ) )
            { std::cerr << "fixture shader: " << ( err ? static_cast< const char* >( err->GetBufferPointer( ) ) : "?" ) << '\n'; std::exit( 1 ); }
            return blob;
        };
    ComPtr<ID3D11VertexShader> fs_vs; ComPtr<ID3D11PixelShader> fs_depth, fs_blit, fs_solid;
    { auto b = compile( "vs", "vs_4_0" ); device->CreateVertexShader( b->GetBufferPointer( ), b->GetBufferSize( ), nullptr, &fs_vs ); }
    { auto b = compile( "ps_depth", "ps_4_0" ); device->CreatePixelShader( b->GetBufferPointer( ), b->GetBufferSize( ), nullptr, &fs_depth ); }
    { auto b = compile( "ps_blit", "ps_4_0" ); device->CreatePixelShader( b->GetBufferPointer( ), b->GetBufferSize( ), nullptr, &fs_blit ); }
    { auto b = compile( "ps_solid", "ps_4_0" ); device->CreatePixelShader( b->GetBufferPointer( ), b->GetBufferSize( ), nullptr, &fs_solid ); }
    ComPtr<ID3D11Buffer> solid_cb; { D3D11_BUFFER_DESC b{}; b.ByteWidth = 16; b.Usage = D3D11_USAGE_DEFAULT; b.BindFlags = D3D11_BIND_CONSTANT_BUFFER; device->CreateBuffer( &b, nullptr, &solid_cb ); }
    ComPtr<ID3D11BlendState> blend_alpha; { D3D11_BLEND_DESC bd{}; auto& r = bd.RenderTarget[ 0 ]; r.BlendEnable = TRUE; r.SrcBlend = D3D11_BLEND_SRC_ALPHA; r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; r.BlendOp = D3D11_BLEND_OP_ADD;
      r.SrcBlendAlpha = D3D11_BLEND_ONE; r.DestBlendAlpha = D3D11_BLEND_ZERO; r.BlendOpAlpha = D3D11_BLEND_OP_ADD; r.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL; device->CreateBlendState( &bd, &blend_alpha ); }
    D3D11_DEPTH_STENCIL_DESC dsd{}; dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    ComPtr<ID3D11DepthStencilState> ds_always; device->CreateDepthStencilState( &dsd, &ds_always );
    ComPtr<ID3D11DepthStencilState> ds_off; { D3D11_DEPTH_STENCIL_DESC d{}; d.DepthEnable = FALSE; device->CreateDepthStencilState( &d, &ds_off ); }
    // "Opaco" que nao muda nada: escrita de depth ligada, teste NEVER.
    ComPtr<ID3D11DepthStencilState> ds_never; { D3D11_DEPTH_STENCIL_DESC d{}; d.DepthEnable = TRUE; d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; d.DepthFunc = D3D11_COMPARISON_NEVER; device->CreateDepthStencilState( &d, &ds_never ); }
    ComPtr<ID3D11RasterizerState> rs; { D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE; device->CreateRasterizerState( &rd, &rs ); }

    // ── cena ──
    camera cam{};
    bool with_viewmodel = true;
    std::vector<sample> scene( W * H );
    std::vector<unsigned char> color( W * H * 4 );
    ComPtr<ID3D11Texture2D> scene_color; ComPtr<ID3D11ShaderResourceView> scene_color_srv;
    { D3D11_TEXTURE2D_DESC td = cd; td.BindFlags = D3D11_BIND_SHADER_RESOURCE; device->CreateTexture2D( &td, nullptr, &scene_color ); device->CreateShaderResourceView( scene_color.Get( ), nullptr, &scene_color_srv ); }
    const auto build_scene = [ & ]( )
        {
            const unsigned char floor_rgb[ 3 ]{ 90, 90, 90 }, sky[ 3 ]{ 100, 140, 200 }, vm[ 3 ]{ 60, 50, 40 };
            const unsigned char top_rgb[ 3 ]{ 150, 110, 70 }, side_rgb[ 3 ]{ 110, 80, 50 };
            const unsigned char walls[ 4 ][ 3 ]{ { 150, 40, 40 }, { 40, 120, 40 }, { 130, 110, 30 }, { 40, 60, 150 } };
            for ( int y = 0; y < H; ++y ) for ( int x = 0; x < W; ++x )
            {
                const auto s = trace_pixel( cam, x, y, with_viewmodel ); scene[ y * W + x ] = s;
                const unsigned char* c = s.kind == hit::floor ? floor_rgb : s.kind == hit::wall ? walls[ s.wall ] : s.kind == hit::sky ? sky
                                       : s.kind == hit::prop_top ? top_rgb : s.kind == hit::prop_side ? side_rgb : vm;
                unsigned char* p = &color[ ( y * W + x ) * 4 ]; p[ 0 ] = c[ 0 ]; p[ 1 ] = c[ 1 ]; p[ 2 ] = c[ 2 ]; p[ 3 ] = 255;
            }
            ctx->UpdateSubresource( scene_color.Get( ), 0, nullptr, color.data( ), W * 4, 0 );
            systems::g_view.mtx = camera_matrix( cam );
        };

    // HUD: retangulo branco embaixo (sobre o chao) e magenta em cima (placar).
    struct rect { int x0, y0, x1, y1; unsigned char r, g, b; };
    const rect huds[ 2 ]{ { 20, 300, 140, 340, 255, 255, 255 }, { 250, 10, 390, 40, 255, 0, 255 } };
    std::vector<std::vector<unsigned char>> hud_pixels;
    for ( const auto& h : huds )
    {
        std::vector<unsigned char> px( ( h.x1 - h.x0 ) * ( h.y1 - h.y0 ) * 4 );
        for ( std::size_t i = 0; i < px.size( ); i += 4 ) { px[ i ] = h.r; px[ i + 1 ] = h.g; px[ i + 2 ] = h.b; px[ i + 3 ] = 255; }
        hud_pixels.push_back( px );
    }
    const auto draw_hud = [ & ]( ID3D11Texture2D* target )
        {
            for ( int i = 0; i < 2; ++i )
            {
                const auto& h = huds[ i ];
                D3D11_BOX box{ UINT( h.x0 ), UINT( h.y0 ), 0, UINT( h.x1 ), UINT( h.y1 ), 1 };
                ctx->UpdateSubresource( target, 0, &box, hud_pixels[ i ].data( ), ( h.x1 - h.x0 ) * 4, 0 );
            }
        };

    const auto depth_value = [ ]( const depth_mode& m, double z )
        {
            const double n = g_near, f = m.far_true;
            const double ndc = m.reversed ? ( -n / ( f - n ) + n * f / ( f - n ) / z ) : ( f / ( f - n ) - n * f / ( f - n ) / z );
            return m.max_depth * ndc;   // viewport [0, MaxDepth]
        };
    int want_filter = 0;   // 0 tudo, 1 sem a caixa, 2 so a caixa
    const auto make_want = [ & ]( const depth_mode& m, bool world, bool viewmodel, double vm_max ) -> ComPtr<ID3D11ShaderResourceView>
        {
            std::vector<float> want( W * H );
            for ( int i = 0; i < W * H; ++i )
            {
                const auto& s = scene[ i ];
                const bool is_vm = s.kind == hit::viewmodel;
                const bool is_prop = s.kind == hit::prop_top || s.kind == hit::prop_side;
                bool draw = is_vm ? viewmodel : ( s.kind != hit::sky && world );
                if ( want_filter == 1 && is_prop ) draw = false;    // mundo sem a caixa
                if ( want_filter == 2 ) draw = world && is_prop;    // so a caixa
                // Viewmodel com faixa propria (MaxDepth pequeno): sempre perto.
                want[ i ] = draw ? float( is_vm ? vm_max * depth_value( depth_mode{ m.reversed, m.tex, m.dsv, m.samples, m.far_true, 1.0 }, s.z ) : depth_value( m, s.z ) ) : -1.0f;
            }
            D3D11_TEXTURE2D_DESC td{}; td.Width = W; td.Height = H; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R32_FLOAT;
            td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sdata{ want.data( ), W * 4, 0 };
            ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11ShaderResourceView> v;
            device->CreateTexture2D( &td, &sdata, &t ); device->CreateShaderResourceView( t.Get( ), nullptr, &v );
            return v;
        };

    // Hooks simulados (o mesmo que hooks::cheat faz).
    bool viewport_hook = true;
    const auto om = [ & ]( UINT n, ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv )
        {
            ID3D11RenderTargetView* rtvs[ 1 ]{ rtv };
            pd::on_set_render_targets( ctx.Get( ), n, n ? rtvs : nullptr, dsv );
            ctx->OMSetRenderTargets( n, n ? rtvs : nullptr, dsv );
        };
    const auto viewport = [ & ]( const D3D11_VIEWPORT& vp )
        {
            if ( viewport_hook ) pd::on_set_viewports( ctx.Get( ), 1, &vp );
            ctx->RSSetViewports( 1, &vp );
        };
    const auto clear = [ & ]( ID3D11DepthStencilView* dsv, float v )
        {
            pd::on_clear_depth( ctx.Get( ), dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, v );
            ctx->ClearDepthStencilView( dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, v, 0 );
        };
    const auto set_ds = [ & ]( ID3D11DepthStencilState* st )
        {
            pd::on_set_depth_stencil_state( ctx.Get( ), st );
            ctx->OMSetDepthStencilState( st, 0 );
        };
    const auto set_blend = [ & ]( ID3D11BlendState* st )
        {
            pd::on_set_blend_state( ctx.Get( ), st );
            const float f[ 4 ]{}; ctx->OMSetBlendState( st, f, 0xffffffff );
        };
    const auto hooked_draw = [ & ]( )
        {
            pd::on_before_draw( ctx.Get( ) );
            ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST ); ctx->Draw( 3, 0 );
            pd::on_draw( ctx.Get( ) );
        };
    const auto fullscreen = [ & ]( ID3D11PixelShader* ps, ID3D11ShaderResourceView* srv, bool depth_state, float max_depth )
        {
            viewport( { 0, 0, float( W ), float( H ), 0, max_depth } );
            ctx->RSSetState( rs.Get( ) );
            set_ds( depth_state ? ds_always.Get( ) : ds_off.Get( ) );
            set_blend( nullptr );
            ctx->VSSetShader( fs_vs.Get( ), nullptr, 0 ); ctx->PSSetShader( ps, nullptr, 0 );
            ctx->PSSetShaderResources( 0, 1, &srv ); ctx->IASetInputLayout( nullptr );
            hooked_draw( );
            ID3D11ShaderResourceView* null_srv{}; ctx->PSSetShaderResources( 0, 1, &null_srv );
            set_ds( nullptr );
        };
    const auto copy = [ & ]( ID3D11Resource* dst, ID3D11Resource* s, bool hooked )
        {
            ctx->CopyResource( dst, s );
            if ( hooked ) pd::on_copy( ctx.Get( ), dst, s, 0, DXGI_FORMAT_UNKNOWN );
        };
    struct panel { int x0, y0, x1, y1; float r, g, b, a; };
    const auto solid = [ & ]( const panel& pnl, bool blend )
        {
            const float c[ 4 ]{ pnl.r, pnl.g, pnl.b, pnl.a };
            ctx->UpdateSubresource( solid_cb.Get( ), 0, nullptr, c, 0, 0 );
            viewport( { float( pnl.x0 ), float( pnl.y0 ), float( pnl.x1 - pnl.x0 ), float( pnl.y1 - pnl.y0 ), 0, 1 } );
            ctx->RSSetState( rs.Get( ) );
            set_ds( ds_off.Get( ) );   // DSV ligado nao recebe escrita (como o Panorama/particulas)
            ctx->VSSetShader( fs_vs.Get( ), nullptr, 0 ); ctx->PSSetShader( fs_solid.Get( ), nullptr, 0 );
            ID3D11Buffer* cbp = solid_cb.Get( ); ctx->PSSetConstantBuffers( 0, 1, &cbp );
            set_blend( blend ? blend_alpha.Get( ) : nullptr );
            hooked_draw( );
            set_blend( nullptr );
        };

    ComPtr<ID3D11Texture2D> offscreen; ComPtr<ID3D11RenderTargetView> offscreen_rtv;
    { D3D11_TEXTURE2D_DESC td = cd; td.Width = 256; td.Height = 256; td.BindFlags = D3D11_BIND_RENDER_TARGET; device->CreateTexture2D( &td, nullptr, &offscreen ); device->CreateRenderTargetView( offscreen.Get( ), nullptr, &offscreen_rtv ); }
    ComPtr<ID3D11Texture2D> composite_tex; ComPtr<ID3D11RenderTargetView> composite_rtv;
    { D3D11_TEXTURE2D_DESC td = cd; td.BindFlags = D3D11_BIND_RENDER_TARGET; device->CreateTexture2D( &td, nullptr, &composite_tex ); device->CreateRenderTargetView( composite_tex.Get( ), nullptr, &composite_rtv ); }
    ComPtr<ID3D11Texture2D> shadow_tex; ComPtr<ID3D11DepthStencilView> shadow_dsv;
    { D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 1024; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R32_TYPELESS; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
      device->CreateTexture2D( &td, nullptr, &shadow_tex ); D3D11_DEPTH_STENCIL_VIEW_DESC dv{}; dv.Format = DXGI_FORMAT_D32_FLOAT; dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
      device->CreateDepthStencilView( shadow_tex.Get( ), &dv, &shadow_dsv ); }
    // CS2: RT final MSAA 4x TYPELESS, cena HDR MSAA, RT auxiliar, painel, cadeia de pos.
    ComPtr<ID3D11Texture2D> cs2_tex, aux_tex, hdr_tex, hdr_resolved, panel_tex;
    ComPtr<ID3D11ShaderResourceView> hdr_resolved_srv;
    ComPtr<ID3D11RenderTargetView> cs2_rtv, aux_rtv, hdr_rtv, panel_rtv;
    { D3D11_TEXTURE2D_DESC td = cd; td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS; td.SampleDesc.Count = 4; td.BindFlags = D3D11_BIND_RENDER_TARGET;
      require( SUCCEEDED( device->CreateTexture2D( &td, nullptr, &cs2_tex ) ), "cs2 composite texture" );
      D3D11_RENDER_TARGET_VIEW_DESC rv{}; rv.Format = DXGI_FORMAT_R8G8B8A8_UNORM; rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
      device->CreateRenderTargetView( cs2_tex.Get( ), &rv, &cs2_rtv );
      td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; device->CreateTexture2D( &td, nullptr, &aux_tex ); device->CreateRenderTargetView( aux_tex.Get( ), nullptr, &aux_rtv );
      td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 4; device->CreateTexture2D( &td, nullptr, &hdr_tex ); device->CreateRenderTargetView( hdr_tex.Get( ), nullptr, &hdr_rtv );
      td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; device->CreateTexture2D( &td, nullptr, &hdr_resolved );
      device->CreateShaderResourceView( hdr_resolved.Get( ), nullptr, &hdr_resolved_srv ); td.BindFlags = D3D11_BIND_RENDER_TARGET;
      td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS; device->CreateTexture2D( &td, nullptr, &panel_tex );
      D3D11_RENDER_TARGET_VIEW_DESC pv{}; pv.Format = DXGI_FORMAT_R8G8B8A8_UNORM; pv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
      device->CreateRenderTargetView( panel_tex.Get( ), &pv, &panel_rtv ); }
    std::vector<ComPtr<ID3D11Texture2D>> chain_tex( 24 ); std::vector<ComPtr<ID3D11RenderTargetView>> chain_rtv( 24 );
    for ( std::size_t k = 0; k < chain_tex.size( ); ++k )
    {
        D3D11_TEXTURE2D_DESC td = cd; td.Width = 32 + UINT( k ) * 8; td.Height = 32; td.BindFlags = D3D11_BIND_RENDER_TARGET;
        device->CreateTexture2D( &td, nullptr, &chain_tex[ k ] ); device->CreateRenderTargetView( chain_tex[ k ].Get( ), nullptr, &chain_rtv[ k ] );
    }
    std::vector<panel> cs2_hud{ { 20, 300, 140, 340, 1, 1, 1, 1 }, { 250, 10, 390, 40, 1, 0, 1, 1 } };
    bool cs2_post = true;
    bool hdr_particle = true;
    bool hdr_late_opaque = false;
    bool hdr_split = false;
    bool hdr_engine_cb = false;
    bool engine_cb_result = false;
    int skybox_votes = 0;
    panel particle2{ 0, 0, 1, 1, 0.0f, 0.0f, 0.9f, 1.0f };
    int hdr_opaque_votes = 20;
    panel particle{ 0, 0, 1, 1, 0.0f, 0.8f, 0.0f, 1.0f };
    bool cs2_tail = true;   // ultimos draws do Panorama no canto (op 178)

    // Frame do motor: sombras, prepass+opaco no DSV da cena (viewport com a
    // faixa do 3D), viewmodel (faixa propria ou clear proprio) e a composicao.
    const auto engine_frame = [ & ]( const depth_mode& m, ID3D11DepthStencilView* dsv, bool separate_viewmodel, compose how )
        {
            const float clear_value = m.reversed ? 0.0f : 1.0f;
            const float maxd = float( m.max_depth );
            om( 0, nullptr, shadow_dsv.Get( ) ); clear( shadow_dsv.Get( ), 1.0f ); om( 0, nullptr, shadow_dsv.Get( ) );
            viewport( { 0, 0, 1024, 1024, 0, 1 } );                                   // sombra: faixa cheia, outro DSV
            clear( dsv, clear_value );
            if ( skybox_votes )
            {
                // 3D skybox: muitos draws com a faixa de TRAS antes do mundo (como no CS2).
                om( 0, nullptr, dsv );
                viewport( { 0, 0, float( W ), float( H ), 0.95f, 1.0f } );
                set_ds( ds_off.Get( ) ); set_blend( nullptr );
                for ( int k = 0; k < skybox_votes; ++k ) hooked_draw( );
            }
            om( 0, nullptr, dsv );
            fullscreen( fs_depth.Get( ), make_want( m, true, false, 1.0 ).Get( ), true, maxd );
            for ( int k = 0; k < 6; ++k ) { om( 0, nullptr, dsv ); fullscreen( fs_solid.Get( ), nullptr, false, maxd ); }   // mais draws do mundo
            if ( separate_viewmodel )
            {
                clear( dsv, clear_value );
                om( 0, nullptr, dsv );
                fullscreen( fs_depth.Get( ), make_want( m, false, true, 1.0 ).Get( ), true, 1.0f );
            }
            else if ( with_viewmodel )
            {
                // Viewmodel no mesmo DSV, viewport com faixa propria (poucos draws).
                const double vm_max = m.reversed ? 1.0 : 0.05;
                om( 0, nullptr, dsv );
                fullscreen( fs_depth.Get( ), make_want( m, false, true, vm_max ).Get( ), true, float( vm_max ) );
            }
            switch ( how )
            {
            case compose::tonemap:
                om( 1, bb_rtv.Get( ), nullptr );
                fullscreen( fs_blit.Get( ), scene_color_srv.Get( ), false, 1.0f );
                om( 1, offscreen_rtv.Get( ), nullptr );
                draw_hud( bb.Get( ) );
                break;
            case compose::copy:
                copy( bb.Get( ), scene_color.Get( ), true );
                om( 1, bb_rtv.Get( ), nullptr );
                for ( const auto& h : huds ) solid( { h.x0, h.y0, h.x1, h.y1, h.r / 255.0f, h.g / 255.0f, h.b / 255.0f, 1.0f }, false );
                break;
            case compose::composite:
                om( 1, composite_rtv.Get( ), nullptr );
                fullscreen( fs_blit.Get( ), scene_color_srv.Get( ), false, 1.0f );
                draw_hud( composite_tex.Get( ) );
                copy( bb.Get( ), composite_tex.Get( ), true );
                break;
            case compose::hdr:
            {
                om( 1, hdr_rtv.Get( ), dsv );
                // Como o CS2 (~105 draws, opaco e translucido intercalados): com
                // hdr_split a caixa so e' desenhada DEPOIS do 1o translucido.
                want_filter = hdr_split ? 1 : 0;
                fullscreen( fs_depth.Get( ), make_want( m, true, false, 1.0 ).Get( ), true, maxd );   // opaco: depth
                want_filter = 0;
                fullscreen( fs_blit.Get( ), scene_color_srv.Get( ), false, maxd );                     // cor do opaco
                set_blend( nullptr ); set_ds( ds_never.Get( ) );
                for ( int k = 0; k < hdr_opaque_votes; ++k ) hooked_draw( );                          // mais opacos
                if ( hdr_engine_cb )
                {
                    // Replay da display list: o callback do motor roda entre layers,
                    // com o OM desligado (bind preguicoso do CS2).
                    om( 0, nullptr, nullptr );
                    engine_cb_result = pd::object_snow_engine_point( );
                    om( 1, hdr_rtv.Get( ), dsv );
                }
                if ( hdr_particle ) solid( particle, true );                                           // 1o translucido
                if ( hdr_split )
                {
                    om( 1, hdr_rtv.Get( ), dsv );
                    want_filter = 2;
                    fullscreen( fs_depth.Get( ), make_want( m, true, false, 1.0 ).Get( ), true, maxd ); // opaco tardio: a caixa
                    want_filter = 0;
                    set_blend( nullptr ); set_ds( ds_never.Get( ) );
                    for ( int k = 0; k < 30; ++k ) hooked_draw( );
                    solid( particle2, true );                                                         // translucido seguinte
                }
                if ( hdr_late_opaque ) { set_blend( nullptr ); set_ds( ds_never.Get( ) ); for ( int k = 0; k < 40; ++k ) hooked_draw( ); }
                set_ds( nullptr );
                ctx->ResolveSubresource( hdr_resolved.Get( ), 0, hdr_tex.Get( ), 0, DXGI_FORMAT_R16G16B16A16_FLOAT );
                pd::on_copy( ctx.Get( ), hdr_resolved.Get( ), hdr_tex.Get( ), 2, DXGI_FORMAT_R16G16B16A16_FLOAT );
                om( 1, bb_rtv.Get( ), nullptr );
                fullscreen( fs_blit.Get( ), hdr_resolved_srv.Get( ), false, 1.0f );                    // tonemap
                om( 1, offscreen_rtv.Get( ), nullptr );
                draw_hud( bb.Get( ) );
                break;
            }
            case compose::unhooked:
                copy( bb.Get( ), scene_color.Get( ), false );
                draw_hud( bb.Get( ) );
                break;
            case compose::cs2:
            {
                for ( int k = 0; k < 4; ++k ) { om( 1, hdr_rtv.Get( ), dsv ); fullscreen( fs_solid.Get( ), nullptr, false, maxd ); }
                ctx->ResolveSubresource( hdr_resolved.Get( ), 0, hdr_tex.Get( ), 0, DXGI_FORMAT_R16G16B16A16_FLOAT );
                pd::on_copy( ctx.Get( ), hdr_resolved.Get( ), hdr_tex.Get( ), 2, DXGI_FORMAT_R16G16B16A16_FLOAT );
                for ( std::size_t k = 0; k < chain_rtv.size( ); ++k ) { om( 1, chain_rtv[ k ].Get( ), nullptr ); solid( { 0, 0, 32, 32, 0, 0, 0, 1 }, false ); }
                om( 1, cs2_rtv.Get( ), nullptr );
                fullscreen( fs_blit.Get( ), scene_color_srv.Get( ), false, 1.0f );    // tonemap (op 115)
                om( 1, aux_rtv.Get( ), nullptr );
                solid( { 0, 0, W, H, 0, 0, 0, 1 }, false );                           // op 116
                om( 1, cs2_rtv.Get( ), nullptr );
                om( 1, cs2_rtv.Get( ), nullptr );
                if ( cs2_post ) solid( { 0, 0, W, H, 0, 0, 0, 0.03f }, true );       // op 118
                om( 1, cs2_rtv.Get( ), dsv );
                clear( dsv, clear_value );                                           // op 119-120
                std::size_t panel_i = 0;
                for ( int round = 0; round < 5; ++round )
                {
                    om( 1, panel_rtv.Get( ), nullptr ); solid( { 0, 0, W, H, 0.1f, 0.1f, 0.1f, 1 }, false );
                    om( 1, chain_rtv[ round ].Get( ), nullptr ); solid( { 0, 0, 32, 32, 0, 0, 0, 1 }, false );
                    om( 1, cs2_rtv.Get( ), dsv );
                    if ( panel_i < cs2_hud.size( ) ) { solid( cs2_hud[ panel_i ], cs2_hud[ panel_i ].a < 1.0f ); ++panel_i; }
                }
                om( 1, cs2_rtv.Get( ), dsv );
                for ( ; panel_i < cs2_hud.size( ); ++panel_i ) solid( cs2_hud[ panel_i ], cs2_hud[ panel_i ].a < 1.0f );
                om( 0, nullptr, dsv );
                om( 1, cs2_rtv.Get( ), dsv );
                om( 1, cs2_rtv.Get( ), nullptr );
                if ( cs2_tail ) solid( { 600, 340, 610, 350, 1, 1, 0, 1 }, false );  // op 178
                ctx->ResolveSubresource( bb.Get( ), 0, cs2_tex.Get( ), 0, DXGI_FORMAT_R8G8B8A8_UNORM );
                pd::on_copy( ctx.Get( ), bb.Get( ), cs2_tex.Get( ), 2, DXGI_FORMAT_R8G8B8A8_UNORM );
                break;
            }
            }
        };
    // Present: o SSAO pede a profundidade todo frame (request) e o postfx chama
    // apply_scene_passes no inicio da cadeia (prepare + vista de debug).
    bool consumer = true;
    const auto present = [ & ]( )
        {
            pd::begin_present( swap.Get( ) );
            if ( consumer ) pd::request( );
            pd::apply_scene_passes( device.Get( ), ctx.Get( ), bb_rtv.Get( ), bb.Get( ) );
            pd::end_present( );
        };

    ComPtr<ID3D11Texture2D> rb_color, rb_depth;
    { D3D11_TEXTURE2D_DESC td = cd; td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; device->CreateTexture2D( &td, nullptr, &rb_color );
      td.Format = DXGI_FORMAT_R32_FLOAT; device->CreateTexture2D( &td, nullptr, &rb_depth ); }
    const auto read_tex = [ & ]( ID3D11Resource* r )
        {
            ctx->CopyResource( rb_color.Get( ), r ); D3D11_MAPPED_SUBRESOURCE mp{}; ctx->Map( rb_color.Get( ), 0, D3D11_MAP_READ, 0, &mp );
            std::vector<unsigned char> out( W * H * 4 );
            for ( int y = 0; y < H; ++y ) std::memcpy( &out[ y * W * 4 ], static_cast< unsigned char* >( mp.pData ) + y * mp.RowPitch, W * 4 );
            ctx->Unmap( rb_color.Get( ), 0 ); return out;
        };
    const auto read_color = [ & ]( ) { return read_tex( bb.Get( ) ); };
    const auto read_ref = [ & ]( ) { return pd::g_state.ref_used >= 0 ? read_tex( pd::g_state.refs[ pd::g_state.ref_used ].tex ) : std::vector<unsigned char>{}; };
    const auto read_depth = [ & ]( )
        {
            std::vector<float> out( W * H, -1.0f );
            if ( !pd::g_state.lin_tex ) return out;
            ctx->CopyResource( rb_depth.Get( ), pd::g_state.lin_tex ); D3D11_MAPPED_SUBRESOURCE mp{}; ctx->Map( rb_depth.Get( ), 0, D3D11_MAP_READ, 0, &mp );
            for ( int y = 0; y < H; ++y ) std::memcpy( &out[ y * W ], static_cast< unsigned char* >( mp.pData ) + y * mp.RowPitch, W * 4 );
            ctx->Unmap( rb_depth.Get( ), 0 ); return out;
        };
    const auto save = [ ]( const char* name, const std::vector<unsigned char>& f ) { std::ofstream o( name, std::ios::binary ); o.write( reinterpret_cast< const char* >( f.data( ) ), f.size( ) ); };
    const auto same_rgb = [ ]( const std::vector<unsigned char>& a, const std::vector<unsigned char>& b )
        {
            if ( a.size( ) != b.size( ) || a.empty( ) ) return false;
            for ( std::size_t i = 0; i < a.size( ); i += 4 ) if ( a[ i ] != b[ i ] || a[ i + 1 ] != b[ i + 1 ] || a[ i + 2 ] != b[ i + 2 ] ) return false;
            return true;
        };
    // Erro relativo da profundidade linear (fora de silhuetas; viewmodel tem que ficar perto).
    const auto depth_error = [ & ]( int& checked, bool& vm_near )
        {
            const auto lin = read_depth( );
            double worst = 0; checked = 0; vm_near = true;
            for ( int i = 0; i < W * H; i += 7 )
            {
                const auto& s = scene[ i ];
                if ( s.kind == hit::sky ) continue;
                if ( s.kind == hit::viewmodel ) { vm_near &= lin[ i ] < pd::k_viewmodel_cut; continue; }
                const int x = i % W, y = i / W;
                bool edge = false;
                for ( int dy = -1; dy <= 1; ++dy ) for ( int dx = -1; dx <= 1; ++dx )
                {
                    const int xx = std::clamp( x + dx, 0, W - 1 ), yy = std::clamp( y + dy, 0, H - 1 );
                    edge |= scene[ yy * W + xx ].kind != s.kind || scene[ yy * W + xx ].wall != s.wall;
                }
                if ( edge ) continue;
                worst = std::max( worst, std::fabs( lin[ i ] - s.z ) / s.z ); ++checked;
            }
            return worst;
        };
    const auto make_depth = [ & ]( const depth_mode& m, ComPtr<ID3D11Texture2D>& tex, ComPtr<ID3D11DepthStencilView>& dsv )
        {
            D3D11_TEXTURE2D_DESC td{}; td.Width = W; td.Height = H; td.MipLevels = td.ArraySize = 1; td.Format = m.tex; td.SampleDesc.Count = m.samples; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
            require( SUCCEEDED( device->CreateTexture2D( &td, nullptr, &tex ) ), "depth texture" );
            D3D11_DEPTH_STENCIL_VIEW_DESC dv{}; dv.Format = m.dsv; dv.ViewDimension = m.samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
            require( SUCCEEDED( device->CreateDepthStencilView( tex.Get( ), &dv, &dsv ) ), "dsv" );
        };
    const auto reset_module = [ & ]( )
        {
            pd::on_resize( );
            pd::g_state.cal_delta = 0; pd::g_state.cal_key = 0; pd::g_state.cal_pending = 1e9;
            pd::g_state.scene_vp_valid = false; pd::g_state.vp_known = false;
            pd::g_state.ref_sel = 0; pd::g_state.ref_votes = 0;
        };
    // Scene sem HUD como a copia pre-HUD tem que ver (cores do fixture).
    const auto scene_rgb = [ & ]( ) { return color; };

    // ════ 1. formatos: linearizacao, composicoes, copia pre-HUD, fg, fallback ════
    const depth_mode modes[ ]{
        { false, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, 4, k_far_matrix, 0.95 },   // como no CS2
        { true,  DXGI_FORMAT_R32_TYPELESS,   DXGI_FORMAT_D32_FLOAT,         1, k_far_matrix },
        { false, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, 1, k_far_matrix },
        { false, DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, 1, k_far_matrix },
    };
    const char* mode_names[ ]{ "D24 MSAA4 standard MaxDepth 0.95 (CS2)", "D32 reversed", "D24 standard", "D32S8 standard" };
    for ( int mi = 0; mi < 4; ++mi )
    {
        const auto& m = modes[ mi ];
        std::cout << "-- " << mode_names[ mi ] << '\n';
        ComPtr<ID3D11Texture2D> dtex; ComPtr<ID3D11DepthStencilView> dsv; make_depth( m, dtex, dsv );
        reset_module( );
        cam = {}; with_viewmodel = true; build_scene( );
        engine_frame( m, dsv.Get( ), false, compose::tonemap ); present( );        // liga a captura
        engine_frame( m, dsv.Get( ), false, compose::tonemap );
        pd::begin_present( swap.Get( ) ); pd::request( );
        require( pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) ), "prepare finds scene depth" );
        require( std::strcmp( pd::g_state.raw_reason, "end of 3d" ) == 0, "depth captured at the end of 3D" );
        require( pd::g_state.raw.desc.Width == W && pd::g_state.raw.desc.SampleDesc.Count == m.samples, "shadow map rejected, scene DSV chosen" );
        require( pd::g_state.scene_vp_valid && std::fabs( pd::g_state.scene_vp_max - m.max_depth ) < 1e-5, "scene viewport range read from RSSetViewports (viewmodel range loses)" );
        {
            int checked; bool vm_near;
            const double worst = depth_error( checked, vm_near );
            std::cout << "   first captured frame: linear depth worst rel error " << worst << " over " << checked << " px\n";
            require( worst < 2e-3, "linear depth correct from the first captured frame" );
            require( vm_near, "viewmodel is near" );
        }
        require( pd::has_hud_reference( ) && same_rgb( read_ref( ), scene_rgb( ) ), "tonemap: pre-HUD copy == scene without HUD" );
        pd::end_present( );

        for ( compose how : { compose::tonemap, compose::copy, compose::composite } )
        {
            const char* names[ ]{ "tonemap", "copy", "composite" };
            for ( int f = 0; f < 3; ++f ) { engine_frame( m, dsv.Get( ), false, how ); present( ); }
            engine_frame( m, dsv.Get( ), false, how );
            pd::begin_present( swap.Get( ) ); pd::request( );
            pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) );
            std::cout << "   " << names[ int( how ) ] << ": ref " << ( pd::has_hud_reference( ) ? pd::g_state.ref_reason[ pd::g_state.ref_used ] : "none" ) << '\n';
            require( pd::has_hud_reference( ) && same_rgb( read_ref( ), scene_rgb( ) ), "every composition: pre-HUD copy == scene without HUD" );
            pd::end_present( );
        }
        require( pd::g_state.learned_src != nullptr, "composite: final target learned" );
        engine_frame( m, dsv.Get( ), false, compose::tonemap ); present( );
        require( pd::g_state.learned_src == nullptr, "target falls back to the back buffer" );

        // Viewmodel com clear proprio: mundo antes do clear, viewmodel = camada da frente.
        engine_frame( m, dsv.Get( ), true, compose::tonemap ); pd::begin_present( swap.Get( ) ); pd::request( );
        require( pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) ), "prepare with mid-frame clear" );
        require( pd::g_state.fg_valid && std::strcmp( pd::g_state.raw_reason, "before clear" ) == 0, "world kept from before the clear, viewmodel as foreground" );
        { int checked; bool vm_near; const double worst = depth_error( checked, vm_near ); require( vm_near && worst < 2e-3, "foreground layer marks the viewmodel, world intact" ); }
        pd::end_present( );
        // Sem hook na copia: profundidade sim, referencia pre-HUD nao.
        engine_frame( m, dsv.Get( ), false, compose::unhooked ); pd::begin_present( swap.Get( ) ); pd::request( );
        require( pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) ) && !pd::has_hud_reference( ), "unhooked composition: depth yes, HUD reference no" );
        pd::end_present( );
        pd::on_resize( );
        require( !pd::g_state.raw.tex && !pd::g_state.lin_tex && !pd::g_state.refs[ 0 ].tex && !pd::g_state.back_buffer && !pd::g_state.learned_src, "resize releases depth resources" );
    }

    const depth_mode cs2{ false, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, 4, k_far_matrix, 0.95 };
    ComPtr<ID3D11Texture2D> dtex; ComPtr<ID3D11DepthStencilView> dsv; make_depth( cs2, dtex, dsv );

    // ════ 2. modelo do viewport: near oscilando 6.5 <-> 7.0 e varredura de camera ════
    {
        reset_module( ); with_viewmodel = true;
        double worst_all = 0;
        int frames = 0;
        for ( double pitch = -60; pitch <= 85; pitch += 29 )
            for ( double yaw = 0; yaw < 360; yaw += 90 )
            {
                g_near = ( frames++ % 2 ) ? 7.0 : 6.5;
                cam = {}; cam.pitch = pitch; cam.yaw = yaw; build_scene( );
                engine_frame( cs2, dsv.Get( ), false, compose::tonemap ); present( );
                engine_frame( cs2, dsv.Get( ), false, compose::tonemap );
                pd::begin_present( swap.Get( ) ); pd::request( );
                if ( pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) ) )
                {
                    int checked; bool vm_near;
                    const double worst = depth_error( checked, vm_near );
                    if ( checked > 500 ) worst_all = std::max( worst_all, worst );
                    require( vm_near, "sweep: viewmodel near" );
                }
                pd::end_present( );
            }
        g_near = 6.5;
        std::cout << "-- viewport model sweep (" << frames << " poses, near 6.5/7.0): worst rel error " << worst_all
                  << ", cal_delta " << pd::g_state.cal_delta << '\n';
        require( worst_all < 3e-3, "viewport model: linear depth right at every pose and near plane" );
        require( pd::g_state.cal_delta == 0.0, "viewport known: probe never overrides the model" );
    }

    // ════ 2b. 3D skybox com faixa de tras [0.95, 1] e mais votos: o mundo continua [0, 0.95] ════
    {
        reset_module( ); with_viewmodel = false;
        cam = {}; cam.pitch = 20; build_scene( );
        skybox_votes = 60;
        for ( int f = 0; f < 30; ++f ) { engine_frame( cs2, dsv.Get( ), false, compose::tonemap ); present( ); }
        skybox_votes = 0;
        std::cout << "-- skybox range votes: scene range [" << pd::g_state.scene_vp_min << ", " << pd::g_state.scene_vp_max << "]\n";
        require( pd::g_state.scene_vp_valid && pd::g_state.scene_vp_min == 0.0f && std::fabs( pd::g_state.scene_vp_max - 0.95f ) < 1e-5f,
                 "skybox back range never replaces the world range" );
    }

    // ════ 3. sem hook de viewport: calibracao por sonda como fallback ════
    {
        reset_module( ); viewport_hook = false; with_viewmodel = false;
        cam = {}; cam.pitch = 35; cam.yaw = 30; build_scene( );
        engine_frame( cs2, dsv.Get( ), false, compose::tonemap ); present( );
        engine_frame( cs2, dsv.Get( ), false, compose::tonemap );
        pd::begin_present( swap.Get( ) ); pd::request( ); pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) );
        int checked; bool vm_near;
        const double before = depth_error( checked, vm_near );
        pd::end_present( );
        for ( int f = 0; f < 400 && pd::g_state.cal_delta == 0.0; ++f ) { engine_frame( cs2, dsv.Get( ), false, compose::tonemap ); present( ); }
        engine_frame( cs2, dsv.Get( ), false, compose::tonemap );
        pd::begin_present( swap.Get( ) ); pd::request( ); pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) );
        const double after = depth_error( checked, vm_near );
        pd::end_present( );
        std::cout << "-- probe fallback (no viewport hook): delta " << pd::g_state.cal_delta << ", worst rel error " << before << " -> " << after << '\n';
        require( !pd::g_state.scene_vp_valid, "no viewport info without the hook" );
        require( std::fabs( pd::g_state.cal_delta + 0.05 ) < 0.002, "probe finds the MaxDepth 0.95 compression" );
        require( after < before * 0.2, "probe fallback fixes the linear depth" );
        // Near oscilando nao derruba a calibracao.
        const double kept = pd::g_state.cal_delta;
        for ( int f = 0; f < 6; ++f ) { g_near = ( f % 2 ) ? 7.0 : 6.5; build_scene( ); engine_frame( cs2, dsv.Get( ), false, compose::tonemap ); present( ); }
        g_near = 6.5;
        require( pd::g_state.cal_delta == kept, "near plane changes keep the calibration" );
        viewport_hook = true; with_viewmodel = true;
    }

    // ════ 4. sequencia real do CS2: copia pre-HUD + hud_mask (vista de debug 3) ════
    {
        reset_module( ); with_viewmodel = false;
        cam = {}; cam.pitch = 20; build_scene( );
        const auto frame_fast = [ & ]( ) { engine_frame( cs2, dsv.Get( ), false, compose::cs2 ); present( ); };
        // Cena do jeito que fica na RT final antes da HUD (tonemap + passe de tela inteira).
        const auto pre_hud_truth = [ & ]( )
            {
                const auto saved = cs2_hud; cs2_hud.clear( ); cs2_tail = false;
                const bool saved_consumer = consumer; consumer = false;
                engine_frame( cs2, dsv.Get( ), false, compose::cs2 );
                const auto truth = read_color( );   // backbuffer = resolve da RT final sem HUD
                pd::begin_present( swap.Get( ) ); pd::end_present( );
                cs2_hud = saved; consumer = saved_consumer; cs2_tail = true;
                return truth;
            };
        const auto has_magenta = [ & ]( const std::vector<unsigned char>& f )
            {
                for ( std::size_t i = 0; i < f.size( ); i += 4 ) if ( f[ i ] > 140 && f[ i + 2 ] > 140 && f[ i + 1 ] < 90 ) return true;
                return false;
            };
        // 1o frame rastreado (o anterior so liga a captura depois do reset): alvo
        // ainda nao aprendido, o resolve final (com HUD) nao vira referencia.
        frame_fast( );
        engine_frame( cs2, dsv.Get( ), false, compose::cs2 );
        pd::begin_present( swap.Get( ) ); pd::request( ); pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) );
        require( !pd::has_hud_reference( ), "cs2: final resolve (HUD inside) is never a reference" );
        pd::end_present( );
        require( pd::g_state.learned_src != nullptr, "cs2: final MSAA TYPELESS target learned in one frame" );
        // Comeca contaminado (copia depois do 1o elemento de HUD) e converge.
        pd::g_state.ref_sel = 2;
        int frames = 0;
        for ( ; frames < 80 && pd::g_state.ref_sel != 1; ++frames ) frame_fast( );
        std::cout << "-- cs2 sequence: sel=" << pd::g_state.ref_sel << " after " << frames << " frames, write changes "
                  << pd::g_state.coverage[ 0 ] << "/" << pd::g_state.coverage[ 1 ] << ", ui " << pd::g_state.coverage[ 2 ] << '\n';
        require( pd::g_state.ref_sel == 1, "cs2: reference = after the full-screen pass, before the HUD" );
        const auto truth = pre_hud_truth( );
        frame_fast( );
        engine_frame( cs2, dsv.Get( ), false, compose::cs2 );
        const auto final_frame = read_color( );
        pd::begin_present( swap.Get( ) ); pd::request( ); pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) );
        const auto ref = read_ref( );
        require( same_rgb( ref, truth ) && !has_magenta( ref ), "cs2: pre-HUD copy == final RT before Panorama (no HUD)" );
        // hud_mask (vista de debug 3): HUD vermelha, mundo = metade da cor.
        pd::apply_scene_passes( device.Get( ), ctx.Get( ), bb_rtv.Get( ), bb.Get( ) );
        const auto dbg = read_color( );
        pd::end_present( );
        const auto at = [ & ]( const std::vector<unsigned char>& f, int x, int y ) { return &f[ ( y * W + x ) * 4 ]; };
        bool hud_red = true, world_clear = true;
        for ( const auto& p : cs2_hud )
            for ( int y = p.y0 + 3; y < p.y1 - 3; y += 3 ) for ( int x = p.x0 + 3; x < p.x1 - 3; x += 3 )
                hud_red &= at( dbg, x, y )[ 0 ] == 255 && at( dbg, x, y )[ 1 ] < 50;
        for ( int y = 120; y < 280; y += 7 ) for ( int x = 200; x < 440; x += 7 )
            world_clear &= std::abs( int( at( dbg, x, y )[ 0 ] ) - int( at( final_frame, x, y )[ 0 ] ) / 2 ) <= 1;
        require( hud_red, "hud_mask = 1 on every HUD pixel" );
        require( world_clear, "hud_mask = 0 on the world" );
        save( "postfx_depth_hud_mask.rgba", dbg );

        // Painel translucido grande: mascara cobre o painel inteiro (dilatada), mundo fora dele limpo.
        cs2_hud.push_back( { 40, 40, 600, 330, 0.05f, 0.05f, 0.08f, 0.5f } );
        for ( int k = 0; k < 20; ++k ) frame_fast( );
        require( pd::g_state.ref_sel == 1, "big panel does not move the reference" );
        engine_frame( cs2, dsv.Get( ), false, compose::cs2 ); present( );
        const auto dbg2 = read_color( );
        bool panel_red = true;
        for ( int y = 45; y < 325; y += 5 ) for ( int x = 45; x < 595; x += 5 ) panel_red &= at( dbg2, x, y )[ 0 ] == 255 && at( dbg2, x, y )[ 1 ] < 50;
        require( panel_red, "hud_mask covers a big translucent panel" );
        cs2_hud.resize( 2 );

        // Sem passe de tela inteira a 2a escrita ja e' HUD: referencia volta pra logo apos o tonemap.
        cs2_post = false;
        for ( int k = 0; k < 40 && pd::g_state.ref_sel != 0; ++k ) frame_fast( );
        require( pd::g_state.ref_sel == 0, "no post pass: reference right after the tonemap" );
        engine_frame( cs2, dsv.Get( ), false, compose::cs2 );
        pd::begin_present( swap.Get( ) ); pd::request( ); pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) );
        require( !has_magenta( read_ref( ) ), "no post pass: reference has no HUD" );
        pd::end_present( );
        cs2_post = true;
    }

    // ════ 6. object snow: no meio do frame, antes dos translucidos ════
    {
        reset_module( ); with_viewmodel = false; g_with_box = true;
        cam = {}; cam.pitch = 20; build_scene( );
        auto& w = settings::g_world.m_weather;
        w = {};
        pd::g_test_ground = 0.0f; pd::g_test_body_count = 0;
        // Particula opaca (alfa 1, blend ligado) na metade esquerda do topo da caixa.
        int bx0 = W, by0 = H, bx1 = 0, by1 = 0, tops = 0;
        for ( int y = 0; y < H; ++y ) for ( int x = 0; x < W; ++x )
            if ( scene[ y * W + x ].kind == hit::prop_top ) { bx0 = std::min( bx0, x ); by0 = std::min( by0, y ); bx1 = std::max( bx1, x ); by1 = std::max( by1, y ); ++tops; }
        require( tops > 400, "fixture: box top visible" );
        particle = { bx0, by0, ( bx0 + bx1 ) / 2, by1 + 1, 0.0f, 0.8f, 0.0f, 1.0f };
        const auto in_particle = [ & ]( int x, int y ) { return x >= particle.x0 && x < particle.x1 && y >= particle.y0 && y < particle.y1; };
        const auto in_hud = [ & ]( int x, int y ) { for ( const auto& h : huds ) if ( x >= h.x0 && x < h.x1 && y >= h.y0 && y < h.y1 ) return true; return false; };
        const auto frame = [ & ]( ) { engine_frame( cs2, dsv.Get( ), false, compose::hdr ); const auto f = read_color( ); present( ); return f; };
        for ( int k = 0; k < 3; ++k ) frame( );
        const auto base = frame( );   // snow desligado
        w.snow_cover.value = true; w.snow_on_objects.value = true; w.snow_cover_amount.value = 1.0f; w.snow_cover_sparkle.value = 0.0f;
        w.snow_cover_color.value = { 240, 245, 255, 255 };
        for ( int k = 0; k < 3; ++k ) frame( );
        const unsigned runs0 = pd::g_state.obj_runs;
        const auto out = frame( );
        std::cout << "-- object snow: status " << pd::g_state.obj_status << ", runs " << pd::g_state.obj_runs - runs0 << '\n';
        require( pd::g_state.obj_runs > runs0 && std::strcmp( pd::g_state.obj_status, "ok" ) == 0, "object snow ran mid-frame at the translucent boundary" );
        int top_white = 0, top_open = 0; bool particle_exact = true, others_exact = true, hud_exact = true;
        for ( int y = 0; y < H; ++y ) for ( int x = 0; x < W; ++x )
        {
            const int i = y * W + x; const auto* o = &out[ i * 4 ]; const auto* b = &base[ i * 4 ];
            const bool same = o[ 0 ] == b[ 0 ] && o[ 1 ] == b[ 1 ] && o[ 2 ] == b[ 2 ];
            if ( in_hud( x, y ) ) { hud_exact &= same; continue; }
            if ( in_particle( x, y ) ) { particle_exact &= same; continue; }
            const auto k = scene[ i ].kind;
            if ( k == hit::prop_top )
            {
                // borda do topo (normal mista) nao conta
                bool inner = true;
                for ( int dy = -2; dy <= 2; ++dy ) for ( int dx = -2; dx <= 2; ++dx )
                    inner &= scene[ std::clamp( y + dy, 0, H - 1 ) * W + std::clamp( x + dx, 0, W - 1 ) ].kind == hit::prop_top;
                if ( inner ) { ++top_open; top_white += std::min( { o[ 0 ], o[ 1 ], o[ 2 ] } ) > 180; }
            }
            else others_exact &= same;
        }
        std::cout << "   box top white " << top_white << "/" << top_open << '\n';
        require( top_white > top_open * 6 / 10, "snow on the prop top" );
        require( particle_exact, "translucent particle drawn after the pass stays on top (bit-identical)" );
        require( others_exact, "floor (player level), walls, prop sides and sky untouched" );
        require( hud_exact, "HUD untouched" );
        save( "postfx_depth_object_snow.rgba", out );

        // Sem translucido no frame: ponto nao achado => sem pass (nunca no Present).
        hdr_particle = false;
        frame( );
        const auto base_np = [ & ]( ) { const auto saved = w; w = {}; const auto f = frame( ); w = saved; return f; }( );
        frame( );
        const unsigned runs1 = pd::g_state.obj_runs;
        const auto out_np = frame( );
        require( pd::g_state.obj_runs == runs1 && same_rgb( out_np, base_np ), "no translucent boundary: pass skipped, frame untouched" );
        hdr_particle = true;

        // Translucido CEDO + opaco tardio (~105 draws, como no log do jogo): a caixa
        // so e' desenhada depois do 1o translucido. O pass incremental pega ela.
        {
            const panel saved_particle = particle;
            particle = { 60, 250, 120, 290, 0.9f, 0.1f, 0.1f, 1.0f };
            particle2 = { 150, 250, 190, 280, 0.0f, 0.0f, 0.9f, 1.0f };
            hdr_split = true; hdr_opaque_votes = 60;
            const auto base_split = [ & ]( ) { const auto saved = w; w = {}; frame( ); const auto f = frame( ); w = saved; return f; }( );
            frame( ); frame( );
            const unsigned runs_before = pd::g_state.obj_runs;
            const auto out_split = frame( );
            const unsigned passes = pd::g_state.obj_runs - runs_before;
            int white = 0, open = 0; bool parts_exact = true, rest_exact = true;
            const auto in_p = [ ]( const panel& q, int x, int y ) { return x >= q.x0 && x < q.x1 && y >= q.y0 && y < q.y1; };
            for ( int y = 0; y < H; ++y ) for ( int x = 0; x < W; ++x )
            {
                const int i = y * W + x; const auto* o = &out_split[ i * 4 ]; const auto* b = &base_split[ i * 4 ];
                const bool same = o[ 0 ] == b[ 0 ] && o[ 1 ] == b[ 1 ] && o[ 2 ] == b[ 2 ];
                if ( in_hud( x, y ) ) { rest_exact &= same; continue; }
                if ( in_p( particle, x, y ) || in_p( particle2, x, y ) ) { parts_exact &= same; continue; }
                if ( scene[ i ].kind == hit::prop_top )
                {
                    bool inner = true;
                    for ( int dy = -2; dy <= 2; ++dy ) for ( int dx = -2; dx <= 2; ++dx )
                        inner &= scene[ std::clamp( y + dy, 0, H - 1 ) * W + std::clamp( x + dx, 0, W - 1 ) ].kind == hit::prop_top;
                    if ( inner ) { ++open; white += std::min( { o[ 0 ], o[ 1 ], o[ 2 ] } ) > 180; }
                }
                else rest_exact &= same;
            }
            std::cout << "   early translucent + late opaque: passes " << passes << ", box top white " << white << "/" << open << '\n';
            require( passes == 2, "first pass at the early translucent + one incremental pass after the late opaque" );
            require( white > open * 6 / 10, "late-drawn prop still gets snow (incremental pass)" );
            require( parts_exact && rest_exact, "particles, floor, walls and HUD untouched in the split case" );
            hdr_split = false; hdr_opaque_votes = 20;
            particle = saved_particle;
        }

        // Gatilho do motor (callback na display list): roda com o par rastreado e
        // desliga a heuristica; sem callback por 30+ frames, a heuristica volta.
        {
            hdr_engine_cb = true;
            frame( ); frame( );
            const unsigned runs_e = pd::g_state.obj_runs;
            const auto out_e = frame( );
            require( engine_cb_result && pd::g_state.obj_runs == runs_e + 1, "engine callback runs the pass once (heuristic off)" );
            require( pd::g_state.engine_fire_frame != 0, "engine trigger recorded" );
            int white = 0, open = 0; bool parts = true;
            for ( int y = 0; y < H; ++y ) for ( int x = 0; x < W; ++x )
            {
                const int i = y * W + x; const auto* o = &out_e[ i * 4 ]; const auto* b = &base[ i * 4 ];
                if ( in_particle( x, y ) ) { parts &= o[ 0 ] == b[ 0 ] && o[ 1 ] == b[ 1 ] && o[ 2 ] == b[ 2 ]; continue; }
                if ( scene[ i ].kind == hit::prop_top )
                {
                    bool inner = true;
                    for ( int dy = -2; dy <= 2; ++dy ) for ( int dx = -2; dx <= 2; ++dx )
                        inner &= scene[ std::clamp( y + dy, 0, H - 1 ) * W + std::clamp( x + dx, 0, W - 1 ) ].kind == hit::prop_top;
                    if ( inner ) { ++open; white += std::min( { o[ 0 ], o[ 1 ], o[ 2 ] } ) > 180; }
                }
            }
            std::cout << "   engine callback (OM unbound): box top white " << white << "/" << open << '\n';
            require( white > open * 6 / 10 && parts, "engine callback: snow on the prop top, particle on top" );
            hdr_engine_cb = false;
            for ( int k = 0; k < 32; ++k ) frame( );
            const unsigned runs_h = pd::g_state.obj_runs;
            frame( );
            require( pd::g_state.obj_runs > runs_h, "no engine callback for 30+ frames: heuristic back" );
        }

        // Pocas v2 (11-13): o mesmo pass do meio do frame desenha manchas d'agua
        // so no chao plano; parede, lateral do prop, ceu, particula e HUD intactos.
        {
            const auto saved = w; w = {};
            frame( ); frame( );
            const auto base_p = frame( );
            w.puddles.value = true; w.puddles_amount.value = 0.45f; w.puddles_reflection.value = 1.0f; w.puddles_ripple.value = 0.6f;
            for ( int k = 0; k < 3; ++k ) frame( );
            const unsigned runs_p = pd::g_state.puddle_runs;
            const auto out_p = frame( );
            int floor_changed = 0, floor_total = 0; bool rest = true, parts = true, hud_same = true;
            for ( int y = 0; y < H; ++y ) for ( int x = 0; x < W; ++x )
            {
                const int i = y * W + x; const auto* o = &out_p[ i * 4 ]; const auto* b = &base_p[ i * 4 ];
                const bool same = o[ 0 ] == b[ 0 ] && o[ 1 ] == b[ 1 ] && o[ 2 ] == b[ 2 ];
                if ( in_hud( x, y ) ) { hud_same &= same; continue; }
                if ( in_particle( x, y ) ) { parts &= same; continue; }
                const auto k = scene[ i ].kind;
                if ( k == hit::floor ) { ++floor_total; floor_changed += !same; }
                else if ( k != hit::prop_top ) rest &= same;   // topo da caixa e' plano: pode empocar
            }
            std::cout << "-- puddles mid-frame: passes " << pd::g_state.puddle_runs - runs_p << ", floor changed " << floor_changed << "/" << floor_total << '\n';
            require( pd::g_state.puddle_runs > runs_p, "puddle pass ran mid-frame" );
            require( floor_changed > floor_total / 20, "puddles drawn on the flat floor" );
            require( floor_changed < floor_total * 9 / 10, "puddles are patches, not the whole floor" );
            require( rest, "puddles: walls, prop sides and sky untouched" );
            require( parts && hud_same, "puddles: translucent particle and HUD untouched" );
            save( "postfx_depth_puddles.rgba", out_p );
            save( "postfx_depth_puddles_base.rgba", base_p );
            w = saved;
            for ( int k = 0; k < 3; ++k ) frame( );
        }

        // Gatilho do motor (RE): heuristica desliga; o ponto do motor roda o pass.
        pd::set_object_snow_engine_trigger( true );
        const unsigned runs2 = pd::g_state.obj_runs;
        frame( );
        require( pd::g_state.obj_runs == runs2, "engine trigger available: heuristic off" );
        pd::set_object_snow_engine_trigger( false );
        w = {};
        g_with_box = false;
        for ( int k = 0; k < 2; ++k ) frame( );
    }

    // ════ 7. lista de layers da view (job thread, leitura crua): ancora A, fallback B ════
    {
        namespace lw = features::world::scene_layers::walk;
        const lw::layout L{};
        const char* names[ ]{ "Depth Prepass Large", "Static Opaque Forward", "Characters Forward", "Characters AlphaTest Forward",
                              "Inferno", "Decals", "Skybox", "label: BeforeTranslucent", "Translucent Forward (Dynamic)", "ViewModelForward" };
        constexpr int n = 10;
        std::vector<std::vector<unsigned char>> layers( n, std::vector<unsigned char>( 0x600 ) );
        std::vector<unsigned char> view( 0x3600 ), elems( 16 * 64 );
        // ordem na lista embaralhada no array (o motor encadeia por indice)
        const int slot_of[ n ]{ 5, 0, 7, 2, 9, 1, 8, 3, 6, 4 };
        for ( int i = 0; i < n; ++i )
        {
            std::strcpy( reinterpret_cast< char* >( layers[ i ].data( ) + L.layer_name ), names[ i ] );
            auto* e = elems.data( ) + 16 * slot_of[ i ];
            *reinterpret_cast< std::uintptr_t* >( e ) = reinterpret_cast< std::uintptr_t >( layers[ i ].data( ) );
            *reinterpret_cast< std::uint16_t* >( e + L.elem_next ) = static_cast< std::uint16_t >( i + 1 < n ? slot_of[ i + 1 ] : 0xFFFF );
        }
        const auto vw = reinterpret_cast< std::uintptr_t >( view.data( ) );
        *reinterpret_cast< std::uint32_t* >( vw + L.list_mem ) = 64;
        *reinterpret_cast< std::uintptr_t* >( vw + L.list_base ) = reinterpret_cast< std::uintptr_t >( elems.data( ) );
        *reinterpret_cast< std::uint16_t* >( vw + L.list_head ) = static_cast< std::uint16_t >( slot_of[ 0 ] );
        *reinterpret_cast< std::uint16_t* >( vw + L.list_count ) = n;
        const auto lay = [ & ]( int i ) { return reinterpret_cast< std::uintptr_t >( layers[ i ].data( ) ); };
        require( lw::classify( vw, lay( 1 ), L ) == -1 && lw::classify( vw, lay( 3 ), L ) == -1, "opaque and the anchor itself: before" );
        require( lw::classify( vw, lay( 4 ), L ) == 1 && lw::classify( vw, lay( 8 ), L ) == 1, "Inferno and translucents: after anchor A" );
        std::vector<unsigned char> stranger( 0x600 );
        require( lw::classify( vw, reinterpret_cast< std::uintptr_t >( stranger.data( ) ), L ) == 0, "layer not in the view: no callback" );
        // Sem o bloco de personagens: ancora B (label) assume.
        std::strcpy( reinterpret_cast< char* >( layers[ 3 ].data( ) + L.layer_name ), "Characters Forward Extra" );
        require( lw::classify( vw, lay( 4 ), L ) == -1 && lw::classify( vw, lay( 8 ), L ) == 1, "fallback anchor B (label: BeforeTranslucent)" );
        // Lista corrompida (indice fora): para sem ler fora.
        *reinterpret_cast< std::uint16_t* >( elems.data( ) + 16 * slot_of[ 2 ] + L.elem_next ) = 5000;
        require( lw::classify( vw, lay( 8 ), L ) == 0, "corrupted next index: stops, no callback" );
        // Lista vazia (sem memoria).
        *reinterpret_cast< std::uint32_t* >( vw + L.list_mem ) = 0x80000000u;
        require( lw::classify( vw, lay( 4 ), L ) == 0, "view without list memory: no callback" );
        std::cout << "-- layer list classify: ok\n";
    }

    // ════ 5. slots restaurados, captura ociosa sem consumidor ════
    {
        ComPtr<ID3D11ShaderResourceView> sentinel; device->CreateShaderResourceView( scene_color.Get( ), nullptr, &sentinel );
        ComPtr<ID3D11SamplerState> samp; { D3D11_SAMPLER_DESC s{}; s.Filter = D3D11_FILTER_ANISOTROPIC; s.MaxAnisotropy = 4; s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; s.MaxLOD = 1; device->CreateSamplerState( &s, &samp ); }
        ComPtr<ID3D11Buffer> cbuf; { D3D11_BUFFER_DESC b{}; b.ByteWidth = 16; b.BindFlags = D3D11_BIND_CONSTANT_BUFFER; device->CreateBuffer( &b, nullptr, &cbuf ); }
        engine_frame( cs2, dsv.Get( ), false, compose::tonemap );
        ID3D11ShaderResourceView* s4[ 4 ]{ sentinel.Get( ), sentinel.Get( ), sentinel.Get( ), sentinel.Get( ) };
        ctx->PSSetShaderResources( 2, 4, s4 ); ID3D11SamplerState* sp = samp.Get( ); ctx->PSSetSamplers( 1, 1, &sp );
        ID3D11Buffer* cbp[ 2 ]{ cbuf.Get( ), cbuf.Get( ) }; ctx->PSSetConstantBuffers( 1, 2, cbp );
        // Como o SSAO usa: prepare + bind + (pass) + unbind.
        pd::begin_present( swap.Get( ) ); pd::request( );
        require( pd::prepare( device.Get( ), ctx.Get( ), bb.Get( ) ) && pd::bind( ctx.Get( ) ), "consumer binds the depth" );
        pd::unbind( ctx.Get( ) );
        pd::apply_scene_passes( device.Get( ), ctx.Get( ), bb_rtv.Get( ), bb.Get( ) );
        pd::end_present( );
        ID3D11ShaderResourceView* got[ 4 ]{}; ctx->PSGetShaderResources( 2, 4, got ); ID3D11SamplerState* gs{}; ctx->PSGetSamplers( 1, 1, &gs ); ID3D11Buffer* gb[ 2 ]{}; ctx->PSGetConstantBuffers( 1, 2, gb );
        bool same = gs == samp.Get( ) && gb[ 0 ] == cbuf.Get( ) && gb[ 1 ] == cbuf.Get( );
        for ( auto* g : got ) { same &= g == sentinel.Get( ); if ( g ) g->Release( ); }
        if ( gs ) gs->Release( ); for ( auto* b : gb ) if ( b ) b->Release( );
        require( same, "extra slots t2..t5 / s1 / b1..b2 restored" );
        ID3D11ShaderResourceView* nulls[ 4 ]{}; ctx->PSSetShaderResources( 2, 4, nulls );
    }

    // Swapchain/backbuffer sem refs nossas: ResizeBuffers do jogo tem que passar.
    pd::on_resize( );
    ctx->ClearState( ); ctx->Flush( ); bb_rtv.Reset( ); bb.Reset( );
    pd::begin_present( swap.Get( ) ); pd::end_present( );
    require( SUCCEEDED( swap->ResizeBuffers( 1, W, H, DXGI_FORMAT_R8G8B8A8_UNORM, 0 ) ), "no lingering back buffer reference" );
    pd::shutdown( );
    require( !pd::g_state.vs && !pd::g_state.depth_cb && !pd::g_state.immediate && !pd::g_state.probe_tex, "shutdown releases everything" );
    DestroyWindow( window );
    if ( g_failures ) { std::cerr << g_failures << " failure(s)\n"; return 1; }
    std::cout << "PASS: postfx depth capture / viewport model / calibration fallback / pre-HUD copy / hud_mask on WARP\n";
    return 0;
}
