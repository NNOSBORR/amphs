// Flash color: troca do PS no draw da "FlashbangOverlay". Visao geral em
// ../flash_color.hpp.
#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/diag.hpp>
#include <core/features/world/flash_color.hpp>

#include <d3dcompiler.h>

namespace features::world::flash_color {

    namespace {

        // t0 = screenshot congelado do motor (g_tFlashbangFrame). Saida
        // premultiplicada: rgb + alvo*(1-a) = lerp(lerp(alvo, frame, sa), tinta, oa).
        constexpr char k_ps[ ] = R"(
cbuffer amphs_flash_color : register(b0)
{
    float4 f_tint;   // rgb = tinta no espaco do alvo, a = overlay alpha (0..1)
    float4 f_p;      // x = screenshot alpha (0..1), y = 1 com frame, zw = 1/tamanho do viewport
    float4 f_vp;     // xy = origem do viewport
};
Texture2D<float4> f_frame : register(t0);
SamplerState f_s : register(s0);
float4 main(float4 pos : SV_Position) : SV_Target0
{
    float oa = saturate(f_tint.a);
    float sa = saturate(f_p.x) * f_p.y;
    float2 uv = (pos.xy - f_vp.xy) * f_p.zw;
    float3 fr = sa > 0.0 ? f_frame.SampleLevel(f_s, uv, 0.0).rgb : float3(0.0, 0.0, 0.0);
    float3 rgb = f_tint.rgb * oa + fr * (sa * (1.0 - oa));
    return float4(rgb, 1.0 - (1.0 - oa) * (1.0 - sa));
}
)";

        constexpr UINT k_srv_scan{ 8 };   // slots de SRV do PS olhados na guarda

        template <typename T>
        void safe_release( T*& p )
        {
            if ( p )
            {
                p->Release( );
                p = nullptr;
            }
        }

        struct saved_state
        {
            ID3D11PixelShader* ps{};
            ID3D11ShaderResourceView* srv{};
            ID3D11SamplerState* sampler{};
            ID3D11Buffer* cb{};
            ID3D11BlendState* blend{};
            FLOAT factor[ 4 ]{};
            UINT mask{};
        };

        struct state
        {
            ID3D11Device* device{};
            ID3D11DeviceContext* immediate{};
            ID3D11PixelShader* ps{};
            ID3D11Buffer* cb{};
            ID3D11SamplerState* sampler{};
            ID3D11BlendState* blend{};
            UINT blend_mask{ D3D11_COLOR_WRITE_ENABLE_ALL };   // write mask do blend criado
            bool tried{};
            bool failed{};

            // settings do frame (Present)
            bool want{};
            float tint[ 3 ]{ 1.0f, 1.0f, 1.0f };   // sRGB 0..1

            // alphas (hook draw_flash_effect)
            std::atomic<float> overlay{};
            std::atomic<float> screenshot{};
            std::atomic<bool> byte_scale{};       // pawn em 0..255 (decidido no 1o valor > 1.5)

            // janela (callbacks da display list) e draw armado
            bool window{};
            bool armed{};
            saved_state saved{};

            // diagnostico
            bool logged_first{};
            bool logged_guard{};
            bool logged_scale{};
            bool logged_no_layer{};
            bool dump_layers{};
            unsigned flashed_frames{};          // frames cego seguidos sem layer
            std::atomic<unsigned> seen_main{};   // FlashbangOverlay gravada (job threads)
            std::atomic<unsigned> seen_other{};
            unsigned last_seen{};
            unsigned sec_layers{}, sec_swaps{}, sec_guard{};
            float sec_raw_max{}, sec_shot_max{};
            std::chrono::steady_clock::time_point next_log{};
        } g{};

        float srgb_to_linear( float c )
        {
            return c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f );
        }

        bool is_srgb_or_float( DXGI_FORMAT f )
        {
            switch ( f )
            {
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
            case DXGI_FORMAT_R16G16B16A16_FLOAT:
            case DXGI_FORMAT_R32G32B32A32_FLOAT:
            case DXGI_FORMAT_R11G11B10_FLOAT:
                return true;
            default:
                return false;
            }
        }

        void ensure_shaders( )
        {
            if ( g.tried || !g.device ) return;
            g.tried = true;
            auto dll = manual_resolver::get_module( L"d3dcompiler_47.dll" );
            const auto compile = dll ? reinterpret_cast< decltype( &D3DCompile ) >( manual_resolver::get_proc( dll, "D3DCompile" ) ) : nullptr;
            const bool sm5 = g.device->GetFeatureLevel( ) >= D3D_FEATURE_LEVEL_11_0;

            ID3DBlob* code{};
            ID3DBlob* errors{};
            bool ok = compile && SUCCEEDED( compile( k_ps, sizeof( k_ps ) - 1, "amphs_flash_color_ps", nullptr, nullptr, "main",
                                                     sm5 ? "ps_5_0" : "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors ) ) && code;
            if ( !ok )
                diag::writef( diag::level::warning, "[flash color] ps FAILED%s%s", errors ? ": " : "",
                              errors ? static_cast< const char* >( errors->GetBufferPointer( ) ) : "" );
            safe_release( errors );
            ok = ok && SUCCEEDED( g.device->CreatePixelShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &g.ps ) );
            safe_release( code );

            if ( ok )
            {
                D3D11_BUFFER_DESC bd{};
                bd.Usage = D3D11_USAGE_DYNAMIC;
                bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                bd.ByteWidth = 48;
                ok = SUCCEEDED( g.device->CreateBuffer( &bd, nullptr, &g.cb ) );

                D3D11_SAMPLER_DESC sd{};
                sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
                sd.MaxLOD = D3D11_FLOAT32_MAX;
                ok = ok && SUCCEEDED( g.device->CreateSamplerState( &sd, &g.sampler ) );
            }
            if ( !ok )
            {
                safe_release( g.ps );
                safe_release( g.cb );
                safe_release( g.sampler );
                g.failed = true;
            }
            diag::writef( ok ? diag::level::info : diag::level::warning, "[flash color] shader %s", ok ? "ready" : "FAILED" );
        }

        // Blend premultiplicado com a write mask do motor (recriado se ela mudar).
        bool ensure_blend( UINT mask )
        {
            if ( g.blend && g.blend_mask == mask ) return true;
            safe_release( g.blend );
            D3D11_BLEND_DESC bd{};
            auto& rt = bd.RenderTarget[ 0 ];
            rt.BlendEnable = TRUE;
            rt.SrcBlend = D3D11_BLEND_ONE;
            rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            rt.BlendOp = D3D11_BLEND_OP_ADD;
            rt.SrcBlendAlpha = D3D11_BLEND_ONE;
            rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
            rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            rt.RenderTargetWriteMask = static_cast< UINT8 >( mask );
            g.blend_mask = mask;
            return SUCCEEDED( g.device->CreateBlendState( &bd, &g.blend ) ) && g.blend;
        }

        bool srv_texture( ID3D11ShaderResourceView* srv, D3D11_TEXTURE2D_DESC& out )
        {
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
            srv->GetDesc( &vd );
            if ( vd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D ) return false;
            ID3D11Resource* res{};
            srv->GetResource( &res );
            ID3D11Texture2D* tex{};
            const bool ok = res && SUCCEEDED( res->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &tex ) ) ) && tex;
            if ( ok ) tex->GetDesc( &out );
            safe_release( tex );
            safe_release( res );
            return ok;
        }

        void restore( ID3D11DeviceContext* c )
        {
            auto& s = g.saved;
            c->PSSetShader( s.ps, nullptr, 0 );
            c->PSSetShaderResources( 0, 1, &s.srv );
            c->PSSetSamplers( 0, 1, &s.sampler );
            c->PSSetConstantBuffers( 0, 1, &s.cb );
            c->OMSetBlendState( s.blend, s.factor, s.mask );
            safe_release( s.ps );
            safe_release( s.srv );
            safe_release( s.sampler );
            safe_release( s.cb );
            safe_release( s.blend );
            g.armed = false;
        }

        // Antes do draw da overlay: guarda (4x4 do g_tColor ligada), acha o
        // frame, monta o cbuffer e troca PS/SRV/sampler/cb/blend.
        void arm( ID3D11DeviceContext* c )
        {
            ID3D11ShaderResourceView* srvs[ k_srv_scan ]{};
            c->PSGetShaderResources( 0, k_srv_scan, srvs );
            bool color_tex{};
            ID3D11ShaderResourceView* frame{};
            D3D11_TEXTURE2D_DESC frame_desc{};
            for ( auto* srv : srvs )
            {
                D3D11_TEXTURE2D_DESC td{};
                if ( !srv || !srv_texture( srv, td ) ) continue;
                if ( td.Width <= 4 && td.Height <= 4 ) color_tex = true;
                else if ( !frame && td.Width >= 64 && td.Height >= 64 && td.SampleDesc.Count == 1 )
                {
                    frame = srv;
                    frame_desc = td;
                }
            }

            ID3D11RenderTargetView* rtv{};
            c->OMGetRenderTargets( 1, &rtv, nullptr );
            D3D11_RENDER_TARGET_VIEW_DESC rd{};
            if ( rtv ) rtv->GetDesc( &rd );
            safe_release( rtv );

            if ( !color_tex || !rd.Format )
            {
                ++g.sec_guard;
                if ( !g.logged_guard )
                {
                    g.logged_guard = true;
                    diag::writef( diag::level::warning, "[flash color] overlay draw without the 4x4 color texture (rtv format %u) - not swapped",
                                  static_cast< unsigned >( rd.Format ) );
                }
                for ( auto*& v : srvs ) safe_release( v );
                return;
            }

            D3D11_VIEWPORT vp{};
            UINT vp_count = 1;
            c->RSGetViewports( &vp_count, &vp );
            if ( !vp_count || vp.Width < 1.0f || vp.Height < 1.0f )
            {
                for ( auto*& v : srvs ) safe_release( v );
                return;
            }

            // tinta no espaco do alvo: UNORM sem sRGB = valor gama direto
            const bool linear = is_srgb_or_float( rd.Format );
            float tint[ 3 ]{};
            for ( int i = 0; i < 3; ++i ) tint[ i ] = linear ? srgb_to_linear( g.tint[ i ] ) : g.tint[ i ];
            const float scale = g.byte_scale.load( std::memory_order_relaxed ) ? 1.0f / 255.0f : 1.0f;
            const float oa = std::clamp( g.overlay.load( std::memory_order_relaxed ) * scale, 0.0f, 1.0f );
            const float sa = std::clamp( g.screenshot.load( std::memory_order_relaxed ) * scale, 0.0f, 1.0f );
            const float k[ 12 ]{ tint[ 0 ], tint[ 1 ], tint[ 2 ], oa,
                                 sa, frame ? 1.0f : 0.0f, 1.0f / vp.Width, 1.0f / vp.Height,
                                 vp.TopLeftX, vp.TopLeftY, 0.0f, 0.0f };
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if ( FAILED( c->Map( g.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
            {
                for ( auto*& v : srvs ) safe_release( v );
                return;
            }
            std::memcpy( mapped.pData, k, sizeof( k ) );
            c->Unmap( g.cb, 0 );

            auto& s = g.saved;
            c->OMGetBlendState( &s.blend, s.factor, &s.mask );
            UINT write_mask = D3D11_COLOR_WRITE_ENABLE_ALL;
            if ( s.blend )
            {
                D3D11_BLEND_DESC bd{};
                s.blend->GetDesc( &bd );
                write_mask = bd.RenderTarget[ 0 ].RenderTargetWriteMask;
            }
            if ( !ensure_blend( write_mask ) )
            {
                safe_release( s.blend );
                for ( auto*& v : srvs ) safe_release( v );
                return;
            }
            c->PSGetShader( &s.ps, nullptr, nullptr );
            s.srv = srvs[ 0 ];   // slot 0 fica com a referencia ate o restore
            srvs[ 0 ] = nullptr;
            c->PSGetSamplers( 0, 1, &s.sampler );
            c->PSGetConstantBuffers( 0, 1, &s.cb );

            c->PSSetShader( g.ps, nullptr, 0 );
            c->PSSetShaderResources( 0, 1, &frame );
            c->PSSetSamplers( 0, 1, &g.sampler );
            c->PSSetConstantBuffers( 0, 1, &g.cb );
            c->OMSetBlendState( g.blend, s.factor, s.mask );
            g.armed = true;
            ++g.sec_swaps;

            if ( !g.logged_first )
            {
                g.logged_first = true;
                diag::writef( diag::level::info,
                              "[flash color] first overlay swap: rtv format %u (%s), viewport %.0fx%.0f, frame %ux%u fmt %u, write mask 0x%x, oa %.2f sa %.2f",
                              static_cast< unsigned >( rd.Format ), linear ? "linear" : "gamma", vp.Width, vp.Height, frame_desc.Width,
                              frame_desc.Height, static_cast< unsigned >( frame_desc.Format ), write_mask, oa, sa );
            }
            for ( auto*& v : srvs ) safe_release( v );
        }

    } // namespace

    void set_alphas( float overlay, float screenshot )
    {
        if ( !std::isfinite( overlay ) ) overlay = 0.0f;
        if ( !std::isfinite( screenshot ) ) screenshot = 0.0f;
        // 0..1 ou 0..255: a overlay comeca no maximo, entao o 1o valor > 1.5 decide
        if ( ( overlay > 1.5f || screenshot > 1.5f ) && !g.byte_scale.load( std::memory_order_relaxed ) )
            g.byte_scale.store( true, std::memory_order_relaxed );
        g.overlay.store( overlay, std::memory_order_relaxed );
        g.screenshot.store( screenshot, std::memory_order_relaxed );
    }

    void on_present( ID3D11Device* device, ID3D11DeviceContext* context )
    {
        if ( device && device != g.device )
        {
            shutdown( );
            g.device = device;
            g.immediate = context;
        }
        // janela nunca atravessa frame; draw armado sem after_draw = devolve o estado
        g.window = false;
        if ( g.armed && g.immediate ) restore( g.immediate );

        const auto& cfg = settings::g_esp.m_projectile.m_overlay.m_grenade_colors;
        // alpha = quanto da cor entra sobre o branco (igual a smoke)
        const auto c = cfg.flash_color.value;
        const auto strength = static_cast< float >( c.a ) / 255.0f;
        const float rgb[ 3 ]{ c.r / 255.0f, c.g / 255.0f, c.b / 255.0f };
        for ( int i = 0; i < 3; ++i ) g.tint[ i ] = 1.0f + ( rgb[ i ] - 1.0f ) * strength;

        const bool want = cfg.flash.value && settings::g_misc.m_removals.flash_alpha.value != 0.0f;
        if ( want ) ensure_shaders( );
        g.want = want && !g.failed && g.ps;

        const float raw = g.overlay.load( std::memory_order_relaxed );
        g.sec_raw_max = std::max( g.sec_raw_max, raw );
        g.sec_shot_max = std::max( g.sec_shot_max, g.screenshot.load( std::memory_order_relaxed ) );

        // cego (alpha cru > 0) e nenhuma FlashbangOverlay gravada em ~2 s
        const unsigned seen = g.seen_main.load( std::memory_order_relaxed ) + g.seen_other.load( std::memory_order_relaxed );
        g.dump_layers = false;
        if ( g.want && raw > 0.0f && seen == g.last_seen )
        {
            if ( ++g.flashed_frames == 240 && !g.logged_no_layer )
            {
                g.logged_no_layer = true;
                g.dump_layers = true;
                diag::writef( diag::level::warning, "[flash color] flashed (raw overlay %.2f, screenshot %.2f) but no FlashbangOverlay layer recorded",
                              raw, g.screenshot.load( std::memory_order_relaxed ) );
            }
        }
        else
            g.flashed_frames = 0;
        g.last_seen = seen;
        if ( g.byte_scale.load( std::memory_order_relaxed ) && !g.logged_scale )
        {
            g.logged_scale = true;
            diag::writef( diag::level::info, "[flash color] pawn flash alphas are 0..255 (raw %.1f)", raw );
        }
        const auto now = std::chrono::steady_clock::now( );
        if ( g.want && now >= g.next_log )
        {
            if ( g.next_log.time_since_epoch( ).count( ) && ( g.sec_layers || g.sec_guard || g.sec_raw_max > 0.0f ) )
                diag::writef( diag::level::info,
                              "[flash color] 10s: overlay layers %u (recorded main %u / other view %u), swaps %u, guard misses %u, raw overlay max %.2f, screenshot max %.2f",
                              g.sec_layers, g.seen_main.load( std::memory_order_relaxed ), g.seen_other.load( std::memory_order_relaxed ), g.sec_swaps,
                              g.sec_guard, g.sec_raw_max, g.sec_shot_max );
            g.next_log = now + std::chrono::seconds( 10 );
            g.sec_layers = g.sec_swaps = g.sec_guard = 0;
            g.sec_raw_max = g.sec_shot_max = 0.0f;
        }
    }

    void note_layer_view( bool main )
    {
        ( main ? g.seen_main : g.seen_other ).fetch_add( 1, std::memory_order_relaxed );
    }

    bool wants_layer_dump( ) { return g.dump_layers; }

    bool wants_layer_hooks( ) { return g.want; }
    bool wants_draw_hooks( ) { return g.want; }

    void on_layer( bool overlay )
    {
        if ( overlay )
        {
            g.window = g.want;
            ++g.sec_layers;
            return;
        }
        g.window = false;
    }

    void on_before_draw( ID3D11DeviceContext* context )
    {
        if ( !g.want || context != g.immediate || !g.window || g.armed ) return;
        g.window = false;   // so o 1o draw da layer
        arm( context );
    }

    void on_after_draw( ID3D11DeviceContext* context )
    {
        if ( g.armed && context == g.immediate ) restore( context );
    }

    void shutdown( )
    {
        if ( g.armed && g.immediate ) restore( g.immediate );
        safe_release( g.ps );
        safe_release( g.cb );
        safe_release( g.sampler );
        safe_release( g.blend );
        g.tried = g.failed = false;
        g.want = g.window = false;
        g.device = nullptr;
        g.immediate = nullptr;
    }

} // namespace features::world::flash_color
