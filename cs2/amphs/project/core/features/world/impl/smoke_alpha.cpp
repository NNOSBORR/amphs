// Smoke transparency: lerp em volta do draw da "MboitFinalPass". Visao geral
// em ../smoke_alpha.hpp.
#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/diag.hpp>
#include <core/features/world/smoke_alpha.hpp>

#include <d3dcompiler.h>

namespace features::world::smoke_alpha {

    namespace {

        // Triangulo fullscreen por SV_VertexID: sem VB/IB/input layout.
        constexpr char k_vs[ ] = R"(
struct VSOut { float4 pos : SV_Position; };
VSOut main(uint id : SV_VertexID)
{
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}
)";

        // t0 = cena antes da smoke, t1 = cena com a smoke do motor. Com MSAA
        // (AMPHS_MS) o PS roda por amostra (SV_SampleIndex) e faz o lerp em cada.
        constexpr char k_ps[ ] = R"(
cbuffer amphs_smoke_alpha : register(b0)
{
    float4 s_p;   // x = opacidade (0..1)
};
#ifdef AMPHS_MS
Texture2DMS<float4> s_before : register(t0);
Texture2DMS<float4> s_after : register(t1);
float4 main(float4 pos : SV_Position, uint sample_index : SV_SampleIndex) : SV_Target0
{
    int2 p = (int2)pos.xy;
    return lerp(s_before.Load(p, sample_index), s_after.Load(p, sample_index), s_p.x);
}
#else
Texture2D<float4> s_before : register(t0);
Texture2D<float4> s_after : register(t1);
float4 main(float4 pos : SV_Position) : SV_Target0
{
    int3 p = int3((int2)pos.xy, 0);
    return lerp(s_before.Load(p), s_after.Load(p), s_p.x);
}
#endif
)";

        template <typename T>
        void safe_release( T*& p )
        {
            if ( p )
            {
                p->Release( );
                p = nullptr;
            }
        }

        struct copy_pair
        {
            ID3D11Texture2D* tex[ 2 ]{};
            ID3D11ShaderResourceView* srv[ 2 ]{};
            UINT w{}, h{};
            DXGI_FORMAT format{ DXGI_FORMAT_UNKNOWN };
            UINT mips{};
            UINT samples{ 1 };
            UINT quality{};
        };

        struct state
        {
            ID3D11Device* device{};
            ID3D11DeviceContext* immediate{};
            ID3D11VertexShader* vs{};
            ID3D11PixelShader* ps{};
            ID3D11PixelShader* ps_ms{};
            ID3D11Buffer* cb{};
            ID3D11BlendState* blend{};
            ID3D11RasterizerState* rs{};
            ID3D11DepthStencilState* dss{};
            copy_pair copies{};
            bool tried{};
            bool failed{};

            // settings do frame (Present)
            bool want{};
            float opacity{ 1.0f };

            // janela (callbacks da display list) e draw armado
            bool window{};
            bool armed{};
            ID3D11RenderTargetView* rtv{};   // alvo do draw da composicao (ref propria)
            ID3D11Resource* res{};           // recurso dele (ref propria)

            // diagnostico
            bool logged_first{};
            bool logged_msaa{};
            bool logged_unusable{};
            unsigned sec_layers{}, sec_swaps{}, sec_closed{};
            std::chrono::steady_clock::time_point next_log{};
        } g{};

        DXGI_FORMAT srv_format( DXGI_FORMAT f )
        {
            switch ( f )
            {
            case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
            case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
            case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
            case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
            case DXGI_FORMAT_R32G32B32A32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_FLOAT;
            case DXGI_FORMAT_R11G11B10_FLOAT: return DXGI_FORMAT_R11G11B10_FLOAT;
            default: return f;
            }
        }

        void release_copies( )
        {
            for ( int i = 0; i < 2; ++i )
            {
                safe_release( g.copies.srv[ i ] );
                safe_release( g.copies.tex[ i ] );
            }
            g.copies = {};
        }

        void disarm( )
        {
            safe_release( g.rtv );
            safe_release( g.res );
            g.armed = false;
        }

        void ensure_shaders( )
        {
            if ( g.tried || !g.device ) return;
            g.tried = true;
            auto dll = manual_resolver::get_module( L"d3dcompiler_47.dll" );
            const auto compile = dll ? reinterpret_cast< decltype( &D3DCompile ) >( manual_resolver::get_proc( dll, "D3DCompile" ) ) : nullptr;
            const bool sm5 = g.device->GetFeatureLevel( ) >= D3D_FEATURE_LEVEL_11_0;

            const auto build = [ & ]( const char* src, std::size_t len, const char* name, const char* target, ID3DBlob** out,
                                      const D3D_SHADER_MACRO* defines = nullptr ) -> bool
                {
                    ID3DBlob* errors{};
                    const bool ok = compile && SUCCEEDED( compile( src, len, name, defines, nullptr, "main", target,
                                                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &errors ) ) && *out;
                    if ( !ok )
                        diag::writef( diag::level::warning, "[smoke alpha] %s FAILED%s%s", name, errors ? ": " : "",
                                      errors ? static_cast< const char* >( errors->GetBufferPointer( ) ) : "" );
                    safe_release( errors );
                    return ok;
                };

            ID3DBlob* vs_code{};
            ID3DBlob* ps_code{};
            bool ok = build( k_vs, sizeof( k_vs ) - 1, "amphs_smoke_alpha_vs", sm5 ? "vs_5_0" : "vs_4_0", &vs_code )
                && build( k_ps, sizeof( k_ps ) - 1, "amphs_smoke_alpha_ps", sm5 ? "ps_5_0" : "ps_4_0", &ps_code );
            ok = ok && SUCCEEDED( g.device->CreateVertexShader( vs_code->GetBufferPointer( ), vs_code->GetBufferSize( ), nullptr, &g.vs ) );
            ok = ok && SUCCEEDED( g.device->CreatePixelShader( ps_code->GetBufferPointer( ), ps_code->GetBufferSize( ), nullptr, &g.ps ) );
            safe_release( vs_code );
            safe_release( ps_code );
            // MSAA: PS por amostra (SV_SampleIndex so em SM 4.1+)
            if ( ok )
            {
                const D3D_SHADER_MACRO ms_defines[ ]{ { "AMPHS_MS", "1" }, { nullptr, nullptr } };
                ID3DBlob* ms_code{};
                if ( build( k_ps, sizeof( k_ps ) - 1, "amphs_smoke_alpha_ps_ms", sm5 ? "ps_5_0" : "ps_4_1", &ms_code, ms_defines ) )
                    (void) g.device->CreatePixelShader( ms_code->GetBufferPointer( ), ms_code->GetBufferSize( ), nullptr, &g.ps_ms );
                safe_release( ms_code );
            }

            if ( ok )
            {
                D3D11_BUFFER_DESC bd{};
                bd.Usage = D3D11_USAGE_DYNAMIC;
                bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                bd.ByteWidth = 16;
                ok = SUCCEEDED( g.device->CreateBuffer( &bd, nullptr, &g.cb ) );

                D3D11_BLEND_DESC blend{};
                blend.RenderTarget[ 0 ].BlendEnable = FALSE;
                blend.RenderTarget[ 0 ].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                ok = ok && SUCCEEDED( g.device->CreateBlendState( &blend, &g.blend ) );

                D3D11_RASTERIZER_DESC rd{};
                rd.FillMode = D3D11_FILL_SOLID;
                rd.CullMode = D3D11_CULL_NONE;
                rd.DepthClipEnable = TRUE;
                ok = ok && SUCCEEDED( g.device->CreateRasterizerState( &rd, &g.rs ) );

                D3D11_DEPTH_STENCIL_DESC dd{};
                dd.DepthEnable = FALSE;
                dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
                dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
                dd.StencilEnable = FALSE;
                ok = ok && SUCCEEDED( g.device->CreateDepthStencilState( &dd, &g.dss ) );
            }
            if ( !ok )
            {
                safe_release( g.vs );
                safe_release( g.ps );
                safe_release( g.ps_ms );
                safe_release( g.cb );
                safe_release( g.blend );
                safe_release( g.rs );
                safe_release( g.dss );
                g.failed = true;
            }
            diag::writef( ok ? diag::level::info : diag::level::warning, "[smoke alpha] shaders %s (msaa variant %s)", ok ? "ready" : "FAILED",
                          g.ps_ms ? "ok" : "missing" );
        }

        bool texture_desc( ID3D11Resource* res, D3D11_TEXTURE2D_DESC& out )
        {
            ID3D11Texture2D* tex{};
            if ( !res || FAILED( res->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &tex ) ) ) || !tex )
                return false;
            tex->GetDesc( &out );
            tex->Release( );
            return true;
        }

        // Duas copias com a MESMA descricao do alvo (CopyResource exige), so com
        // bind de SRV. Recriadas quando o alvo muda de tamanho/formato.
        bool ensure_copies( const D3D11_TEXTURE2D_DESC& td )
        {
            auto& c = g.copies;
            if ( c.tex[ 0 ] && c.tex[ 1 ] && c.w == td.Width && c.h == td.Height && c.format == td.Format && c.mips == td.MipLevels
                 && c.samples == td.SampleDesc.Count && c.quality == td.SampleDesc.Quality )
                return true;
            release_copies( );

            D3D11_TEXTURE2D_DESC d{};
            d.Width = td.Width;
            d.Height = td.Height;
            d.MipLevels = td.MipLevels;
            d.ArraySize = 1;
            d.Format = td.Format;
            d.SampleDesc = td.SampleDesc;   // CopyResource exige o mesmo sample count
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;

            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = srv_format( td.Format );
            if ( td.SampleDesc.Count > 1 )
                sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
            else
            {
                sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                sd.Texture2D.MipLevels = 1;
            }

            for ( int i = 0; i < 2; ++i )
            {
                if ( FAILED( g.device->CreateTexture2D( &d, nullptr, &c.tex[ i ] ) ) || !c.tex[ i ]
                     || FAILED( g.device->CreateShaderResourceView( c.tex[ i ], &sd, &c.srv[ i ] ) ) || !c.srv[ i ] )
                {
                    if ( !g.logged_unusable )
                    {
                        g.logged_unusable = true;
                        diag::writef( diag::level::warning, "[smoke alpha] copy %ux%u format %u failed", td.Width, td.Height,
                                      static_cast< unsigned >( td.Format ) );
                    }
                    release_copies( );
                    return false;
                }
            }
            c.w = td.Width;
            c.h = td.Height;
            c.format = td.Format;
            c.mips = td.MipLevels;
            c.samples = td.SampleDesc.Count;
            c.quality = td.SampleDesc.Quality;
            return true;
        }

        // Antes do draw da composicao: guarda o alvo e copia a cena sem smoke.
        void arm( ID3D11DeviceContext* c )
        {
            ID3D11RenderTargetView* rtv{};
            c->OMGetRenderTargets( 1, &rtv, nullptr );
            if ( !rtv ) return;
            ID3D11Resource* res{};
            rtv->GetResource( &res );
            D3D11_TEXTURE2D_DESC td{};
            if ( !res || !texture_desc( res, td ) || td.ArraySize != 1 || td.MipLevels < 1 )
            {
                if ( !g.logged_unusable )
                {
                    g.logged_unusable = true;
                    diag::writef( diag::level::warning, "[smoke alpha] composition target unusable (array %u mips %u)", td.ArraySize, td.MipLevels );
                }
                safe_release( res );
                rtv->Release( );
                return;
            }
            if ( td.SampleDesc.Count > 1 && !g.ps_ms )
            {
                if ( !g.logged_msaa )
                {
                    g.logged_msaa = true;
                    diag::writef( diag::level::warning, "[smoke alpha] composition target has MSAA x%u and no per-sample PS: off", td.SampleDesc.Count );
                }
                res->Release( );
                rtv->Release( );
                return;
            }
            if ( !ensure_copies( td ) )
            {
                res->Release( );
                rtv->Release( );
                return;
            }
            c->CopyResource( g.copies.tex[ 0 ], res );
            g.rtv = rtv;   // fica com as referencias ate o after_draw
            g.res = res;
            g.armed = true;
            if ( !g.logged_first )
            {
                g.logged_first = true;
                diag::writef( diag::level::info, "[smoke alpha] first composition: target %ux%u format %u samples %u", td.Width, td.Height,
                              static_cast< unsigned >( td.Format ), td.SampleDesc.Count );
            }
        }

        // Depois do draw: copia a cena com smoke e escreve lerp(A, B, f) no alvo.
        // Todo estado tocado e' salvo/restaurado (estamos no meio do stream do motor).
        void resolve( ID3D11DeviceContext* c )
        {
            auto* rtv = g.rtv;
            auto* res = g.res;
            g.rtv = nullptr;
            g.res = nullptr;
            g.armed = false;
            if ( !rtv || !res )
            {
                safe_release( rtv );
                safe_release( res );
                return;
            }
            c->CopyResource( g.copies.tex[ 1 ], res );

            float k[ 4 ]{ g.opacity, 0.0f, 0.0f, 0.0f };
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if ( SUCCEEDED( c->Map( g.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
            {
                std::memcpy( mapped.pData, k, sizeof( k ) );
                c->Unmap( g.cb, 0 );
            }
            else
            {
                rtv->Release( );
                res->Release( );
                return;
            }

            // ── salva ──
            ID3D11VertexShader* s_vs{};
            ID3D11PixelShader* s_ps{};
            ID3D11GeometryShader* s_gs{};
            ID3D11HullShader* s_hs{};
            ID3D11DomainShader* s_ds{};
            c->VSGetShader( &s_vs, nullptr, nullptr );
            c->PSGetShader( &s_ps, nullptr, nullptr );
            c->GSGetShader( &s_gs, nullptr, nullptr );
            c->HSGetShader( &s_hs, nullptr, nullptr );
            c->DSGetShader( &s_ds, nullptr, nullptr );
            ID3D11ShaderResourceView* s_srv[ 2 ]{};
            c->PSGetShaderResources( 0, 2, s_srv );
            ID3D11Buffer* s_cb{};
            c->PSGetConstantBuffers( 0, 1, &s_cb );
            ID3D11BlendState* s_blend{};
            FLOAT s_factor[ 4 ]{};
            UINT s_mask{};
            c->OMGetBlendState( &s_blend, s_factor, &s_mask );
            ID3D11DepthStencilState* s_dss{};
            UINT s_ref{};
            c->OMGetDepthStencilState( &s_dss, &s_ref );
            ID3D11RasterizerState* s_rs{};
            c->RSGetState( &s_rs );
            D3D11_VIEWPORT s_vp[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{};
            UINT s_vp_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
            c->RSGetViewports( &s_vp_count, s_vp );
            ID3D11InputLayout* s_layout{};
            c->IAGetInputLayout( &s_layout );
            D3D11_PRIMITIVE_TOPOLOGY s_topo{};
            c->IAGetPrimitiveTopology( &s_topo );
            ID3D11RenderTargetView* s_rtv[ D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ]{};
            ID3D11DepthStencilView* s_dsv{};
            c->OMGetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, s_rtv, &s_dsv );

            // ── passe ──
            D3D11_VIEWPORT vp{};
            vp.Width = static_cast< float >( g.copies.w );
            vp.Height = static_cast< float >( g.copies.h );
            vp.MaxDepth = 1.0f;
            c->OMSetRenderTargets( 1, &rtv, nullptr );
            c->RSSetViewports( 1, &vp );
            c->RSSetState( g.rs );
            c->OMSetDepthStencilState( g.dss, 0 );
            const FLOAT zero[ 4 ]{};
            c->OMSetBlendState( g.blend, zero, 0xffffffffu );
            c->GSSetShader( nullptr, nullptr, 0 );
            c->HSSetShader( nullptr, nullptr, 0 );
            c->DSSetShader( nullptr, nullptr, 0 );
            c->VSSetShader( g.vs, nullptr, 0 );
            c->PSSetShader( g.copies.samples > 1 ? g.ps_ms : g.ps, nullptr, 0 );
            c->PSSetShaderResources( 0, 2, g.copies.srv );
            c->PSSetConstantBuffers( 0, 1, &g.cb );
            c->IASetInputLayout( nullptr );
            c->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
            c->Draw( 3, 0 );

            // ── restaura ──
            ID3D11ShaderResourceView* nulls[ 2 ]{};
            c->PSSetShaderResources( 0, 2, nulls );
            c->OMSetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, s_rtv, s_dsv );
            c->IASetPrimitiveTopology( s_topo );
            c->IASetInputLayout( s_layout );
            c->RSSetViewports( s_vp_count, s_vp );
            c->RSSetState( s_rs );
            c->OMSetDepthStencilState( s_dss, s_ref );
            c->OMSetBlendState( s_blend, s_factor, s_mask );
            c->PSSetConstantBuffers( 0, 1, &s_cb );
            c->PSSetShaderResources( 0, 2, s_srv );
            c->VSSetShader( s_vs, nullptr, 0 );
            c->PSSetShader( s_ps, nullptr, 0 );
            c->GSSetShader( s_gs, nullptr, 0 );
            c->HSSetShader( s_hs, nullptr, 0 );
            c->DSSetShader( s_ds, nullptr, 0 );

            for ( auto*& v : s_rtv ) safe_release( v );
            safe_release( s_dsv );
            safe_release( s_layout );
            safe_release( s_rs );
            safe_release( s_dss );
            safe_release( s_blend );
            safe_release( s_cb );
            safe_release( s_srv[ 0 ] );
            safe_release( s_srv[ 1 ] );
            safe_release( s_vs );
            safe_release( s_ps );
            safe_release( s_gs );
            safe_release( s_hs );
            safe_release( s_ds );
            rtv->Release( );
            res->Release( );
            ++g.sec_swaps;
        }

    } // namespace

    void on_present( ID3D11Device* device, ID3D11DeviceContext* context )
    {
        if ( device && device != g.device )
        {
            shutdown( );
            g.device = device;
            g.immediate = context;
        }
        // janela nunca atravessa frame; draw armado sem after_draw = solta as refs
        g.window = false;
        if ( g.armed ) disarm( );

        const auto& cfg = settings::g_esp.m_projectile.m_overlay.m_grenade_colors;
        const auto pct = std::isfinite( cfg.smoke_density.value ) ? cfg.smoke_density.value : 100.0f;
        g.opacity = std::clamp( pct / 100.0f, 0.0f, 1.0f );
        const bool want = cfg.smoke_transparency.value && !settings::g_misc.m_removals.smoke.value && g.opacity < 0.995f;
        if ( want ) ensure_shaders( );
        g.want = want && !g.failed && g.ps && g.vs;

        const auto now = std::chrono::steady_clock::now( );
        if ( g.want && now >= g.next_log )
        {
            if ( g.next_log.time_since_epoch( ).count( ) )
                diag::writef( diag::level::info, "[smoke alpha] 10s: final layers %u, resolves %u, closed-without-draw %u, opacity %.2f",
                              g.sec_layers, g.sec_swaps, g.sec_closed, g.opacity );
            g.next_log = now + std::chrono::seconds( 10 );
            g.sec_layers = g.sec_swaps = g.sec_closed = 0;
        }
    }

    bool wants_layer_hooks( ) { return g.want; }
    bool wants_draw_hooks( ) { return g.want; }

    void on_layer( bool final_pass )
    {
        if ( final_pass )
        {
            g.window = g.want;
            ++g.sec_layers;
            return;
        }
        // qualquer outra layer fecha a janela (draw da composicao nao veio)
        if ( g.window || g.armed ) ++g.sec_closed;
        g.window = false;
        if ( g.armed ) disarm( );
    }

    void on_before_draw( ID3D11DeviceContext* context )
    {
        if ( !g.want || context != g.immediate || !g.window || g.armed ) return;
        g.window = false;   // so o 1o draw da layer
        arm( context );
    }

    void on_after_draw( ID3D11DeviceContext* context )
    {
        if ( g.armed && context == g.immediate ) resolve( context );
    }

    void on_resize( )
    {
        if ( g.armed ) disarm( );
        release_copies( );
    }

    void shutdown( )
    {
        if ( g.armed ) disarm( );
        release_copies( );
        safe_release( g.vs );
        safe_release( g.ps );
        safe_release( g.ps_ms );
        safe_release( g.cb );
        safe_release( g.blend );
        safe_release( g.rs );
        safe_release( g.dss );
        g.tried = g.failed = false;
        g.want = g.window = false;
        g.device = nullptr;
        g.immediate = nullptr;
    }

} // namespace features::world::smoke_alpha
