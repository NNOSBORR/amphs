// Glow outline: troca do PS do "Glows: Stencil To Screen". Visao geral em
// ../glow_outline.hpp.
#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/diag.hpp>
#include <protection/game_addresses.hpp>
#include <core/features/esp/glow_outline.hpp>

#include <d3dcompiler.h>

namespace features::esp::glow_outline {

    namespace {

        // t0 = blur do motor (campo do corpo / pre-teste), t1 = silhueta full-res.
        // Estilos (settings glow.style): 0 outline, 2 saiyan, 3 kurama, 4 neon,
        // 5 pulse, 6 electric, 7 rainbow, 8 dashed (1 = glow do motor, sem troca).
        // Linhas: distancia euclidiana ate o texel de silhueta mais perto (busca
        // bruta, raio pequeno). Auras (saiyan/kurama): campo = blur do motor
        // amostrado esticado pra baixo (a chama sobe) + ruido rolando com o tempo.
        constexpr char k_hlsl[ ] = R"(
cbuffer amphs_glow_outline : register(b0)
{
    float4 o_vp;    // xy = origem do viewport, zw = 1/tamanho
    float4 o_size;  // xy = silhueta (texels), zw = blur (texels)
    float4 o_p;     // x = espessura/tamanho (px), y = texels de silhueta por px, z = usa blur, w = alpha
    float4 o_q;     // x = estilo, y = tempo (s), z = velocidade, w = 1 / brilho de pico das cores
};

Texture2D<float4> o_coarse : register(t0);
#ifdef AMPHS_MS
Texture2DMS<float4> o_mask : register(t1);
float4 mask_at(int2 p) { return o_mask.Load(clamp(p, int2(0, 0), int2(o_size.xy) - 1), 0); }
#else
Texture2D<float4> o_mask : register(t1);
float4 mask_at(int2 p) { return o_mask.Load(int3(clamp(p, int2(0, 0), int2(o_size.xy) - 1), 0)); }
#endif

// o motor limpa a silhueta com (0,0,0,1): alpha e' 1 na tela toda, so o rgb diz onde ha boneco
float cover(float4 s) { return max(max(s.r, s.g), s.b); }

float4 coarse_px(int2 p) { return o_coarse.Load(int3(clamp(p, int2(0, 0), int2(o_size.zw) - 1), 0)); }

float coarse_at(float2 uv) { return cover(coarse_px(int2(uv * o_size.zw))); }

// bilinear manual (sem sampler): o blur e' 1/4 da tela, ponto fica quadriculado
float4 coarse_lin(float2 uv)
{
    float2 t = uv * o_size.zw - 0.5;
    int2 i = (int2)floor(t);
    float2 f = t - floor(t);
    float4 a = lerp(coarse_px(i), coarse_px(i + int2(1, 0)), f.x);
    float4 b = lerp(coarse_px(i + int2(0, 1)), coarse_px(i + int2(1, 1)), f.x);
    return lerp(a, b, f.y);
}

float hash21(float2 p)
{
    p = frac(p * float2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return frac(p.x * p.y);
}

float vnoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(hash21(i), hash21(i + float2(1, 0)), u.x), lerp(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), u.x), u.y);
}

float fbm(float2 p)
{
    float a = 0.5, s = 0.0;
    [unroll] for (int i = 0; i < 4; ++i)
    {
        s += a * vnoise(p);
        p = p * 2.03 + 17.1;
        a *= 0.5;
    }
    return s;
}

float3 hue3(float h) { return saturate(abs(frac(h + float3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0); }

float3 tint(float3 c) { return c / max(max(max(c.r, c.g), c.b), 1e-4); }

// Campo do corpo visto de uv, esticado pra baixo (o pixel acima do boneco "ve"
// o boneco): 0 longe, ~1 colado. rgb = cor do boneco mais forte achado.
float aura_field(float2 uv, float height_px, float sway_px, float t, out float3 rgb)
{
    float f = 0.0;
    rgb = 0.0;
    [unroll] for (int k = 0; k < 8; ++k)
    {
        float kk = k / 7.0;
        float sway = (vnoise(float2(uv.y * 24.0 + k * 3.1, t * 1.7)) - 0.5) * sway_px;
        float4 c = coarse_lin(uv + float2(sway, kk * height_px) * o_vp.zw);
        float v = saturate(cover(c) * o_q.w) * (1.0 - kk * 0.8);
        if (v > f) { f = v; rgb = c.rgb; }
    }
    return f;
}

float4 aura_saiyan(float2 uv, float2 q, float t, float size)
{
    // saiyan: labaredas finas subindo, miolo branco-dourado, tremida rapida
    float3 body;
    float f = aura_field(uv, size * 9.0, 7.0, t, body);
    float n = fbm(float2(q.x * 0.045, q.y * 0.016 + t * 2.4));
    float streak = pow(saturate(1.0 - abs(vnoise(float2(q.x * 0.11, t * 1.3)) * 2.0 - 1.0)), 4.0);
    float flame = f > 0.02 ? saturate(f * 1.9 - (1.0 - n) * 1.15 + streak * 0.35 * f) : 0.0;
    float core = saturate((flame - 0.5) * 2.4);
    float3 c = lerp(tint(body) * 1.25, float3(1.0, 0.97, 0.82) * 1.8, core);
    float flick = 0.82 + 0.18 * vnoise(float2(t * 14.0, 3.7));
    return float4(c, saturate(flame * 1.5) * flick);
}

float4 aura_kurama(float2 uv, float2 q, float t, float size)
{
    // kurama: manto de chakra grosso e borbulhando, borda escura estilo anime
    float3 body;
    float f = aura_field(uv, size * 5.0, 4.0, t * 0.6, body);
    float b = fbm(q * 0.05 + float2(0.0, t * 1.4));
    float cells = vnoise(q * 0.11 + float2(t * 0.4, t * 2.2));
    float v = f > 0.02 ? f * 1.55 + (b - 0.5) * 0.85 + (cells - 0.5) * 0.35 : 0.0;
    float edge = smoothstep(0.34, 0.42, v);
    float k = saturate((v - 0.42) * 2.0);
    float3 c = lerp(float3(0.65, 0.07, 0.0), float3(1.0, 0.36, 0.02), saturate(k * 2.0));
    c = lerp(c, float3(1.0, 0.86, 0.38), saturate(k * 2.0 - 1.0));
    float rim = 1.0 - smoothstep(0.42, 0.5, v);
    c *= lerp(1.4, 0.3, rim);
    return float4(c, edge * 0.95);
}

float4 main(float4 pos : SV_Position) : SV_Target0
{
    float2 uv = (pos.xy - o_vp.xy) * o_vp.zw;
    float2 q = (pos.xy - o_vp.xy) * (1080.0 * o_vp.w);   // px normalizados pra 1080p
    int st = (int)(o_q.x + 0.5);
    float s = o_p.y;
    float2 mp = uv * o_size.xy;
    if (cover(mask_at(int2(mp))) > 0.003) discard;

    if (st == 2 || st == 3)
    {
        if (o_p.z < 0.5) discard;   // aura precisa do blur
        float4 r;
        [branch] if (st == 2) r = aura_saiyan(uv, q, o_q.y * o_q.z, o_p.x);
        else r = aura_kurama(uv, q, o_q.y * o_q.z, o_p.x);
        if (r.a <= 0.003) discard;
        return float4(r.rgb, r.a * o_p.w);
    }

    float t = o_p.x;
    float time = o_q.y * o_q.z;
    float reach = t + (st == 6 ? 4.0 : 1.0);
    float halo = 0.0;

    if (o_p.z > 0.5)
    {
        float2 r = reach * o_vp.zw;
        float2 d = r * 0.7071;
        float c = coarse_at(uv);
        c = max(c, coarse_at(uv + float2(r.x, 0.0)));
        c = max(c, coarse_at(uv - float2(r.x, 0.0)));
        c = max(c, coarse_at(uv + float2(0.0, r.y)));
        c = max(c, coarse_at(uv - float2(0.0, r.y)));
        c = max(c, coarse_at(uv + d));
        c = max(c, coarse_at(uv - d));
        c = max(c, coarse_at(uv + float2(d.x, -d.y)));
        c = max(c, coarse_at(uv + float2(-d.x, d.y)));
        if (c <= 0.0) discard;
        if (st == 4 || st == 5) halo = saturate(cover(coarse_lin(uv)) * o_q.w);
    }

    int ri = (int)ceil(reach);
    float best = reach * reach + 1.0;
    float4 col = 0.0;
    [loop] for (int y = -ri; y <= ri; ++y)
    {
        [loop] for (int x = -ri; x <= ri; ++x)
        {
            float d2 = (float)(x * x + y * y);
            if (d2 >= best) continue;
            float4 m = mask_at(int2(mp + float2(x, y) * s));
            if (cover(m) > 0.003) { best = d2; col = m; }
        }
    }
    bool hit = best <= reach * reach;
    float dist = hit ? sqrt(best) : reach + 1.0;
    float line_a = saturate(t + 1.0 - dist);

    float3 rgb;
    float a;
    if (st == 4)
    {
        // neon: nucleo claro nitido + halo curto do proprio blur
        if (!hit) col = coarse_lin(uv);
        float3 base = tint(col.rgb);
        float glow = pow(halo, 1.6) * 0.75;
        a = max(line_a, glow);
        if (a <= 0.003) discard;
        rgb = lerp(base, lerp(base, 1.0, 0.55) * 1.6, line_a);
    }
    else if (st == 5)
    {
        // pulse: linha + ondas saindo do corpo (distancia aproximada pelo blur)
        if (!hit) col = coarse_lin(uv);
        float wave = saturate(sin((halo * 5.0 - time * 2.2) * 6.2831853) * 3.0 - 2.0) * halo;
        a = max(line_a, wave * 0.85);
        if (a <= 0.003) discard;
        rgb = tint(col.rgb) * (1.0 + 0.4 * line_a);
    }
    else if (st == 6)
    {
        // electric: linha deslocada por ruido rapido, pisca
        if (!hit) discard;
        float j = vnoise(q * 0.14 + float2(time * 11.0, -time * 7.0)) - 0.5;
        float r0 = 1.0 + t * 0.5 + j * (3.0 + t * 0.5);
        float band = saturate(1.0 - abs(dist - r0) / max(t * 0.45, 0.75));
        float on = step(0.22, vnoise(float2(time * 18.0, q.y * 0.004)));
        a = band * lerp(0.35, 1.0, on);
        if (a <= 0.003) discard;
        rgb = lerp(tint(col.rgb), float3(0.85, 0.93, 1.0), 0.55) * 1.7;
    }
    else
    {
        if (!hit || line_a <= 0.0) discard;
        a = line_a;
        rgb = col.rgb;
        if (st == 7)
            rgb = hue3(frac(time * 0.25 + (q.x + q.y) * 0.0015)) * 1.2;   // rainbow
        else if (st == 8)
        {
            float period = t * 4.0 + 8.0;                                 // dashed
            a *= step(frac((q.x + q.y) / period - time * 0.8), 0.55);
            if (a <= 0.0) discard;
        }
    }
    return float4(rgb, a * o_p.w);
}
)";

        struct constants
        {
            float vp[ 4 ];
            float size[ 4 ];
            float p[ 4 ];
            float q[ 4 ];
        };
        static_assert( sizeof( constants ) == 64 );

        constexpr float k_min_thickness{ 1.0f };
        constexpr float k_max_thickness{ 8.0f };
        constexpr int k_srv_scan{ 8 };        // slots t# olhados no draw da composicao
        constexpr int k_max_snapshots{ 0 };
        constexpr int k_style_engine{ 1 };    // glow do motor: sem troca
        constexpr int k_style_count{ 9 };

        template <typename T>
        void safe_release( T*& p )
        {
            if ( p )
            {
                p->Release( );
                p = nullptr;
            }
        }

        struct mask_cache
        {
            ID3D11Resource* res{};           // referencia propria (mantem o ponteiro unico)
            ID3D11ShaderResourceView* srv{};
            UINT w{}, h{};
            bool ms{};
        };

        struct state
        {
            ID3D11Device* device{};
            ID3D11DeviceContext* immediate{};
            ID3D11PixelShader* ps{};
            ID3D11PixelShader* ps_ms{};
            ID3D11Buffer* cb{};
            ID3D11BlendState* blend{};
            bool tried{};
            bool failed{};

            // settings do frame (Present)
            bool want{};
            float thickness{ 2.0f };
            int style{};
            float speed{ 1.0f };
            float inv_peak{ 1.0f };          // normaliza o blur (cor * cobertura) pra cobertura
            std::chrono::steady_clock::time_point epoch{ std::chrono::steady_clock::now( ) };

            // r_csgo_outline_glow_scaledenom
            bool denom_saved{};
            int denom_original{};

            std::uint64_t frame{ 1 };

            // janelas (callbacks da display list)
            bool solid_window{};
            bool blur_window{};
            bool compose_window{};

            mask_cache mask{};
            std::uint64_t mask_frame{};
            const void* blur_res{};          // so identidade
            UINT blur_w{}, blur_h{};
            std::uint64_t blur_frame{};

            // troca
            bool swapped{};
            ID3D11PixelShader* saved_ps{};
            ID3D11Buffer* saved_cb{};
            ID3D11ShaderResourceView* saved_srv[ 2 ]{};
            ID3D11BlendState* saved_blend{};
            FLOAT saved_factor[ 4 ]{};
            UINT saved_mask{};

            // diagnostico
            bool logged_mask{};
            bool logged_swap{};
            bool logged_mask_fail{};
            unsigned sec_swaps{};
            unsigned sec_guard{};
            std::chrono::steady_clock::time_point next_log{};

            // contadores da janela de 10 s (diagnostico em jogo)
            bool compose_open{};             // dentro da layer de composicao (conta draws)
            unsigned c_solid{}, c_mask{}, c_blur{}, c_compose{}, c_compose_draws{}, c_stale{};
            unsigned compose_draws_frame{}, compose_draws_max{};
            int snapshots{};
            std::chrono::steady_clock::time_point next_snapshot{};
        } g{};

        bool texture_desc( ID3D11Resource* res, D3D11_TEXTURE2D_DESC& out );

        // ── diagnostico: leitura de volta (so algumas vezes, trava a GPU) ──

        float half_to_float( std::uint16_t h )
        {
            const std::uint32_t sign = ( h & 0x8000u ) << 16;
            std::uint32_t exp = ( h >> 10 ) & 0x1Fu;
            std::uint32_t man = h & 0x3FFu;
            std::uint32_t bits{};
            if ( exp == 0 )
            {
                if ( man == 0 ) bits = sign;
                else
                {
                    exp = 127 - 15 + 1;
                    while ( !( man & 0x400u ) ) { man <<= 1; --exp; }
                    man &= 0x3FFu;
                    bits = sign | ( exp << 23 ) | ( man << 13 );
                }
            }
            else if ( exp == 31 ) bits = sign | 0x7F800000u | ( man << 13 );
            else bits = sign | ( ( exp - 15 + 127 ) << 23 ) | ( man << 13 );
            float f;
            std::memcpy( &f, &bits, sizeof( f ) );
            return f;
        }

        struct tex_stats
        {
            UINT w{}, h{};
            unsigned fmt{};
            unsigned nonzero{};
            UINT x0{ ~0u }, y0{ ~0u }, x1{}, y1{};
            float maxc[ 4 ]{};
            float center[ 4 ]{};
            bool decoded{};
        };

        bool read_stats( ID3D11DeviceContext* c, ID3D11Resource* res, tex_stats& st )
        {
            D3D11_TEXTURE2D_DESC td{};
            if ( !texture_desc( res, td ) || td.SampleDesc.Count > 1 ) return false;
            st.w = td.Width;
            st.h = td.Height;
            st.fmt = static_cast< unsigned >( td.Format );
            D3D11_TEXTURE2D_DESC sd = td;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.BindFlags = 0;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            sd.MiscFlags = 0;
            ID3D11Texture2D* staging{};
            if ( FAILED( g.device->CreateTexture2D( &sd, nullptr, &staging ) ) || !staging ) return false;
            c->CopySubresourceRegion( staging, 0, 0, 0, 0, res, 0, nullptr );
            D3D11_MAPPED_SUBRESOURCE m{};
            if ( FAILED( c->Map( staging, 0, D3D11_MAP_READ, 0, &m ) ) )
            {
                staging->Release( );
                return false;
            }
            int bpp = 0;
            int kind = 0;   // 1 rgba8, 2 bgra8, 3 rgba16f, 4 rgba32f
            switch ( td.Format )
            {
            case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: bpp = 4; kind = 1; break;
            case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: bpp = 4; kind = 2; break;
            case DXGI_FORMAT_R16G16B16A16_TYPELESS: case DXGI_FORMAT_R16G16B16A16_FLOAT: bpp = 8; kind = 3; break;
            case DXGI_FORMAT_R32G32B32A32_TYPELESS: case DXGI_FORMAT_R32G32B32A32_FLOAT: bpp = 16; kind = 4; break;
            case DXGI_FORMAT_R11G11B10_FLOAT: case DXGI_FORMAT_R10G10B10A2_TYPELESS: case DXGI_FORMAT_R10G10B10A2_UNORM: bpp = 4; break;
            default: bpp = static_cast< int >( m.RowPitch / std::max( td.Width, 1u ) ); break;
            }
            st.decoded = kind != 0;
            const auto decode = [ & ]( const std::uint8_t* px, float out[ 4 ] )
                {
                    if ( kind == 1 ) for ( int i = 0; i < 4; ++i ) out[ i ] = px[ i ] / 255.0f;
                    else if ( kind == 2 ) { out[ 0 ] = px[ 2 ] / 255.0f; out[ 1 ] = px[ 1 ] / 255.0f; out[ 2 ] = px[ 0 ] / 255.0f; out[ 3 ] = px[ 3 ] / 255.0f; }
                    else if ( kind == 3 ) for ( int i = 0; i < 4; ++i ) { std::uint16_t h; std::memcpy( &h, px + i * 2, 2 ); out[ i ] = half_to_float( h ); }
                    else if ( kind == 4 ) std::memcpy( out, px, 16 );
                };
            for ( UINT y = 0; bpp > 0 && y < td.Height; ++y )
            {
                const auto* row = static_cast< const std::uint8_t* >( m.pData ) + static_cast< std::size_t >( y ) * m.RowPitch;
                for ( UINT x = 0; x < td.Width; ++x )
                {
                    const auto* px = row + static_cast< std::size_t >( x ) * bpp;
                    bool nz = false;
                    for ( int i = 0; i < bpp; ++i ) nz |= px[ i ] != 0;
                    if ( !nz ) continue;
                    ++st.nonzero;
                    st.x0 = std::min( st.x0, x ); st.y0 = std::min( st.y0, y );
                    st.x1 = std::max( st.x1, x ); st.y1 = std::max( st.y1, y );
                    if ( kind )
                    {
                        float v[ 4 ]{};
                        decode( px, v );
                        for ( int i = 0; i < 4; ++i ) st.maxc[ i ] = std::max( st.maxc[ i ], v[ i ] );
                    }
                }
            }
            if ( kind && st.nonzero )
            {
                const UINT cx = ( st.x0 + st.x1 ) / 2, cy = ( st.y0 + st.y1 ) / 2;
                decode( static_cast< const std::uint8_t* >( m.pData ) + static_cast< std::size_t >( cy ) * m.RowPitch + static_cast< std::size_t >( cx ) * bpp, st.center );
            }
            c->Unmap( staging, 0 );
            staging->Release( );
            return true;
        }

        void log_stats( const char* label, const tex_stats& st )
        {
            if ( !st.nonzero )
            {
                diag::writef( diag::level::info, "[glow outline] snap %s %ux%u fmt %u: EMPTY", label, st.w, st.h, st.fmt );
                return;
            }
            diag::writef( diag::level::info, "[glow outline] snap %s %ux%u fmt %u: %u px, bbox [%u,%u]-[%u,%u], max (%.3f %.3f %.3f %.3f), center (%.3f %.3f %.3f %.3f)%s",
                          label, st.w, st.h, st.fmt, st.nonzero, st.x0, st.y0, st.x1, st.y1, st.maxc[ 0 ], st.maxc[ 1 ], st.maxc[ 2 ], st.maxc[ 3 ],
                          st.center[ 0 ], st.center[ 1 ], st.center[ 2 ], st.center[ 3 ], st.decoded ? "" : " (raw)" );
        }

        // Estado do motor no draw da composicao (antes da troca).
        void log_engine_state( ID3D11DeviceContext* c )
        {
            ID3D11DepthStencilState* dss{};
            UINT ref{};
            c->OMGetDepthStencilState( &dss, &ref );
            if ( dss )
            {
                D3D11_DEPTH_STENCIL_DESC d{};
                dss->GetDesc( &d );
                diag::writef( diag::level::info, "[glow outline] snap ds: depth %d func %d write %d | stencil %d read 0x%x write 0x%x ref %u front func %d pass %d fail %d | back func %d",
                              d.DepthEnable, d.DepthFunc, d.DepthWriteMask, d.StencilEnable, d.StencilReadMask, d.StencilWriteMask, ref,
                              d.FrontFace.StencilFunc, d.FrontFace.StencilPassOp, d.FrontFace.StencilFailOp, d.BackFace.StencilFunc );
                dss->Release( );
            }
            else
                diag::writef( diag::level::info, "[glow outline] snap ds: default (null)" );

            ID3D11BlendState* bs{};
            FLOAT factor[ 4 ]{};
            UINT mask{};
            c->OMGetBlendState( &bs, factor, &mask );
            if ( bs )
            {
                D3D11_BLEND_DESC d{};
                bs->GetDesc( &d );
                const auto& r = d.RenderTarget[ 0 ];
                diag::writef( diag::level::info, "[glow outline] snap blend: on %d src %d dst %d op %d | srcA %d dstA %d opA %d | write 0x%x",
                              r.BlendEnable, r.SrcBlend, r.DestBlend, r.BlendOp, r.SrcBlendAlpha, r.DestBlendAlpha, r.BlendOpAlpha, r.RenderTargetWriteMask );
                bs->Release( );
            }
            else
                diag::writef( diag::level::info, "[glow outline] snap blend: default (null)" );

            ID3D11RenderTargetView* rtv{};
            ID3D11DepthStencilView* dsv{};
            c->OMGetRenderTargets( 1, &rtv, &dsv );
            D3D11_TEXTURE2D_DESC rt{};
            if ( rtv )
            {
                ID3D11Resource* res{};
                rtv->GetResource( &res );
                texture_desc( res, rt );
                safe_release( res );
            }
            diag::writef( diag::level::info, "[glow outline] snap rt %ux%u fmt %u x%u, dsv %s", rt.Width, rt.Height, static_cast< unsigned >( rt.Format ),
                          rt.SampleDesc.Count, dsv ? "bound" : "none" );
            safe_release( rtv );
            safe_release( dsv );

            ID3D11ShaderResourceView* srvs[ k_srv_scan ]{};
            c->PSGetShaderResources( 0, k_srv_scan, srvs );
            for ( int i = 0; i < k_srv_scan; ++i )
            {
                if ( !srvs[ i ] ) continue;
                ID3D11Resource* res{};
                srvs[ i ]->GetResource( &res );
                D3D11_TEXTURE2D_DESC td{};
                D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
                srvs[ i ]->GetDesc( &sd );
                texture_desc( res, td );
                diag::writef( diag::level::info, "[glow outline] snap ps t%d: %ux%u fmt %u view %d x%u%s%s", i, td.Width, td.Height,
                              static_cast< unsigned >( sd.Format ), sd.ViewDimension, td.SampleDesc.Count,
                              res == g.blur_res ? " <= blur Y target" : "", res == g.mask.res ? " <= silhouette" : "" );
                safe_release( res );
                safe_release( srvs[ i ] );
            }

            ID3D11Buffer* cbs[ 4 ]{};
            c->PSGetConstantBuffers( 0, 4, cbs );
            for ( int i = 0; i < 4; ++i )
            {
                if ( !cbs[ i ] ) continue;
                D3D11_BUFFER_DESC bd{};
                cbs[ i ]->GetDesc( &bd );
                float v[ 16 ]{};
                D3D11_BUFFER_DESC sd{};
                sd.ByteWidth = bd.ByteWidth;
                sd.Usage = D3D11_USAGE_STAGING;
                sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                ID3D11Buffer* staging{};
                if ( SUCCEEDED( g.device->CreateBuffer( &sd, nullptr, &staging ) ) && staging )
                {
                    c->CopyResource( staging, cbs[ i ] );
                    D3D11_MAPPED_SUBRESOURCE m{};
                    if ( SUCCEEDED( c->Map( staging, 0, D3D11_MAP_READ, 0, &m ) ) )
                    {
                        std::memcpy( v, m.pData, std::min<std::size_t>( sizeof( v ), bd.ByteWidth ) );
                        c->Unmap( staging, 0 );
                    }
                    staging->Release( );
                }
                diag::writef( diag::level::info, "[glow outline] snap ps cb%d %u B: %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f",
                              i, bd.ByteWidth, v[ 0 ], v[ 1 ], v[ 2 ], v[ 3 ], v[ 4 ], v[ 5 ], v[ 6 ], v[ 7 ], v[ 8 ], v[ 9 ], v[ 10 ], v[ 11 ],
                              v[ 12 ], v[ 13 ], v[ 14 ], v[ 15 ] );
                cbs[ i ]->Release( );
            }
        }

        DXGI_FORMAT srv_format( DXGI_FORMAT f )
        {
            switch ( f )
            {
            case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
            case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
            case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
            case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
            case DXGI_FORMAT_R32G32B32A32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_FLOAT;
            case DXGI_FORMAT_R16G16_TYPELESS: return DXGI_FORMAT_R16G16_FLOAT;
            case DXGI_FORMAT_R8G8_TYPELESS: return DXGI_FORMAT_R8G8_UNORM;
            case DXGI_FORMAT_R8_TYPELESS: return DXGI_FORMAT_R8_UNORM;
            default: return f;
            }
        }

        void release_mask( )
        {
            safe_release( g.mask.srv );
            safe_release( g.mask.res );
            g.mask = {};
            g.mask_frame = 0;
        }

        void ensure_shaders( )
        {
            if ( g.tried || !g.device ) return;
            g.tried = true;
            auto dll = manual_resolver::get_module( L"d3dcompiler_47.dll" );
            const auto compile = dll ? reinterpret_cast< decltype( &D3DCompile ) >( manual_resolver::get_proc( dll, "D3DCompile" ) ) : nullptr;
            const char* target = g.device->GetFeatureLevel( ) >= D3D_FEATURE_LEVEL_11_0 ? "ps_5_0" : "ps_4_1";

            const auto build = [ & ]( const D3D_SHADER_MACRO* defines, ID3D11PixelShader** out ) -> bool
                {
                    ID3DBlob* code{};
                    ID3DBlob* errors{};
                    bool ok = compile && SUCCEEDED( compile( k_hlsl, sizeof( k_hlsl ) - 1, "amphs_glow_outline", defines, nullptr, "main", target,
                                                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors ) ) && code;
                    ok = ok && SUCCEEDED( g.device->CreatePixelShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, out ) );
                    if ( !ok )
                        diag::writef( diag::level::warning, "[glow outline] PS%s FAILED%s%s", defines ? " (ms)" : "", errors ? ": " : "",
                                      errors ? static_cast< const char* >( errors->GetBufferPointer( ) ) : "" );
                    safe_release( code );
                    safe_release( errors );
                    return ok;
                };

            const D3D_SHADER_MACRO ms_defines[ ]{ { "AMPHS_MS", "1" }, { nullptr, nullptr } };
            bool ok = build( nullptr, &g.ps );
            // MS e' opcional: so serve se a silhueta vier com MSAA
            if ( ok ) (void) build( ms_defines, &g.ps_ms );

            if ( ok )
            {
                D3D11_BUFFER_DESC bd{};
                bd.Usage = D3D11_USAGE_DYNAMIC;
                bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                bd.ByteWidth = sizeof( constants );
                ok = SUCCEEDED( g.device->CreateBuffer( &bd, nullptr, &g.cb ) );

                D3D11_BLEND_DESC blend{};
                auto& rt = blend.RenderTarget[ 0 ];
                rt.BlendEnable = TRUE;
                rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
                rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
                rt.BlendOp = D3D11_BLEND_OP_ADD;
                rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
                rt.DestBlendAlpha = D3D11_BLEND_ONE;
                rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
                rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                ok = ok && SUCCEEDED( g.device->CreateBlendState( &blend, &g.blend ) );
            }
            if ( !ok )
            {
                safe_release( g.ps );
                safe_release( g.ps_ms );
                safe_release( g.cb );
                safe_release( g.blend );
                g.failed = true;
            }
            diag::writef( ok ? diag::level::info : diag::level::warning, "[glow outline] shaders %s (ms variant %s)", ok ? "ready" : "FAILED",
                          g.ps_ms ? "ok" : "missing" );
        }

        bool write_constants( ID3D11DeviceContext* c, const constants& data )
        {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if ( FAILED( c->Map( g.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) ) return false;
            std::memcpy( mapped.pData, &data, sizeof( data ) );
            c->Unmap( g.cb, 0 );
            return true;
        }

        // Recurso do RT0 ligado agora (referencia nova; o chamador solta).
        ID3D11Resource* bound_rt( ID3D11DeviceContext* c )
        {
            ID3D11RenderTargetView* rtv{};
            c->OMGetRenderTargets( 1, &rtv, nullptr );
            if ( !rtv ) return nullptr;
            ID3D11Resource* res{};
            rtv->GetResource( &res );
            rtv->Release( );
            return res;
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

        // Silhueta: 1o draw da Solid Color. Textura do pool do motor: o ponteiro
        // e' estavel entre frames, SRV so e' recriado quando muda.
        void capture_mask( ID3D11DeviceContext* c )
        {
            auto* res = bound_rt( c );
            if ( !res ) return;
            if ( res == g.mask.res )
            {
                res->Release( );
                g.mask_frame = g.frame;
                return;
            }
            release_mask( );
            D3D11_TEXTURE2D_DESC td{};
            if ( !texture_desc( res, td ) || !( td.BindFlags & D3D11_BIND_SHADER_RESOURCE ) || td.ArraySize != 1 )
            {
                if ( !g.logged_mask_fail )
                {
                    g.logged_mask_fail = true;
                    diag::writef( diag::level::warning, "[glow outline] silhouette target unusable (bind 0x%x array %u)", td.BindFlags, td.ArraySize );
                }
                res->Release( );
                return;
            }
            const bool ms = td.SampleDesc.Count > 1;
            if ( ms && !g.ps_ms )
            {
                res->Release( );
                return;
            }
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = srv_format( td.Format );
            if ( ms )
                sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
            else
            {
                sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                sd.Texture2D.MipLevels = 1;
            }
            if ( FAILED( g.device->CreateShaderResourceView( res, &sd, &g.mask.srv ) ) || !g.mask.srv )
            {
                if ( !g.logged_mask_fail )
                {
                    g.logged_mask_fail = true;
                    diag::writef( diag::level::warning, "[glow outline] silhouette SRV failed (format %u)", static_cast< unsigned >( td.Format ) );
                }
                res->Release( );
                return;
            }
            g.mask.res = res;   // fica com a referencia
            g.mask.w = td.Width;
            g.mask.h = td.Height;
            g.mask.ms = ms;
            g.mask_frame = g.frame;
            if ( !g.logged_mask )
            {
                g.logged_mask = true;
                diag::writef( diag::level::info, "[glow outline] silhouette %ux%u format %u samples %u", td.Width, td.Height,
                              static_cast< unsigned >( td.Format ), td.SampleDesc.Count );
            }
        }

        void capture_blur( ID3D11DeviceContext* c )
        {
            auto* res = bound_rt( c );
            if ( !res ) return;
            D3D11_TEXTURE2D_DESC td{};
            if ( texture_desc( res, td ) )
            {
                g.blur_res = res;
                g.blur_w = td.Width;
                g.blur_h = td.Height;
                g.blur_frame = g.frame;
            }
            res->Release( );
        }

        // SRV do blur ligado no draw da composicao (guarda + pre-teste). Devolve
        // referencia nova em out (ou nullptr se o SRV nao serve de Texture2D).
        bool find_blur_input( ID3D11DeviceContext* c, ID3D11ShaderResourceView*& out, UINT& w, UINT& h )
        {
            out = nullptr;
            ID3D11ShaderResourceView* srvs[ k_srv_scan ]{};
            c->PSGetShaderResources( 0, k_srv_scan, srvs );
            bool found = false;
            for ( auto*& srv : srvs )
            {
                if ( !srv ) continue;
                if ( !found )
                {
                    ID3D11Resource* res{};
                    srv->GetResource( &res );
                    D3D11_TEXTURE2D_DESC td{};
                    const bool same = res && ( res == g.blur_res || ( texture_desc( res, td ) && td.Width == g.blur_w && td.Height == g.blur_h ) );
                    if ( same && res != g.mask.res )
                    {
                        found = true;
                        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
                        srv->GetDesc( &sd );
                        if ( sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D )
                        {
                            out = srv;
                            srv = nullptr;   // passa a referencia
                            w = g.blur_w;
                            h = g.blur_h;
                        }
                    }
                    safe_release( res );
                }
                safe_release( srv );
            }
            return found;
        }

        void restore( ID3D11DeviceContext* c )
        {
            if ( !g.swapped ) return;
            c->PSSetShader( g.saved_ps, nullptr, 0 );
            c->PSSetConstantBuffers( 0, 1, &g.saved_cb );
            c->PSSetShaderResources( 0, 2, g.saved_srv );
            c->OMSetBlendState( g.saved_blend, g.saved_factor, g.saved_mask );
            safe_release( g.saved_ps );
            safe_release( g.saved_cb );
            safe_release( g.saved_srv[ 0 ] );
            safe_release( g.saved_srv[ 1 ] );
            safe_release( g.saved_blend );
            g.swapped = false;
        }

        void try_swap( ID3D11DeviceContext* c )
        {
            if ( !g.ps || !g.mask.srv ) return;
            if ( g.mask_frame != g.frame || g.blur_frame != g.frame )
            {
                ++g.c_stale;
                return;
            }
            if ( g.mask.ms && !g.ps_ms ) return;

            D3D11_VIEWPORT vp{};
            UINT count = 1;
            c->RSGetViewports( &count, &vp );
            if ( !count || vp.Width < 1.0f || vp.Height < 1.0f ) return;

            // desenhando na propria silhueta = nao e' a composicao
            if ( auto* rt = bound_rt( c ) )
            {
                const bool self = rt == g.mask.res;
                rt->Release( );
                if ( self ) return;
            }
            else
                return;

            ID3D11ShaderResourceView* coarse{};
            UINT cw{}, ch{};
            if ( !find_blur_input( c, coarse, cw, ch ) )
            {
                ++g.sec_guard;
                return;
            }

            // snapshot (readback trava a GPU): k_max_snapshots > 0 so pra depurar em jogo
            if ( g.snapshots < k_max_snapshots && std::chrono::steady_clock::now( ) >= g.next_snapshot )
            {
                tex_stats ms{};
                if ( read_stats( c, g.mask.res, ms ) && ms.nonzero )
                {
                    ++g.snapshots;
                    g.next_snapshot = std::chrono::steady_clock::now( ) + std::chrono::seconds( 5 );
                    diag::writef( diag::level::info, "[glow outline] ---- snapshot %d (frame %llu, viewport %.0fx%.0f at %.0f,%.0f, thickness %.1f) ----",
                                  g.snapshots, static_cast< unsigned long long >( g.frame ), vp.Width, vp.Height, vp.TopLeftX, vp.TopLeftY, g.thickness );
                    log_stats( "silhouette", ms );
                    if ( coarse )
                    {
                        ID3D11Resource* res{};
                        coarse->GetResource( &res );
                        tex_stats bs{};
                        if ( read_stats( c, res, bs ) ) log_stats( "blur", bs );
                        safe_release( res );
                    }
                    log_engine_state( c );
                }
            }

            constants k{};
            k.vp[ 0 ] = vp.TopLeftX;
            k.vp[ 1 ] = vp.TopLeftY;
            k.vp[ 2 ] = 1.0f / vp.Width;
            k.vp[ 3 ] = 1.0f / vp.Height;
            k.size[ 0 ] = static_cast< float >( g.mask.w );
            k.size[ 1 ] = static_cast< float >( g.mask.h );
            k.size[ 2 ] = static_cast< float >( cw );
            k.size[ 3 ] = static_cast< float >( ch );
            k.p[ 0 ] = g.thickness;
            k.p[ 1 ] = static_cast< float >( g.mask.w ) / vp.Width;
            k.p[ 2 ] = coarse ? 1.0f : 0.0f;
            k.p[ 3 ] = 1.0f;
            k.q[ 0 ] = static_cast< float >( g.style );
            k.q[ 1 ] = std::fmod( std::chrono::duration<float>( std::chrono::steady_clock::now( ) - g.epoch ).count( ), 3600.0f );
            k.q[ 2 ] = g.speed;
            k.q[ 3 ] = g.inv_peak;
            if ( !write_constants( c, k ) )
            {
                safe_release( coarse );
                return;
            }

            c->PSGetShader( &g.saved_ps, nullptr, nullptr );
            c->PSGetConstantBuffers( 0, 1, &g.saved_cb );
            c->PSGetShaderResources( 0, 2, g.saved_srv );
            c->OMGetBlendState( &g.saved_blend, g.saved_factor, &g.saved_mask );
            g.swapped = true;

            ID3D11ShaderResourceView* srvs[ 2 ]{ coarse, g.mask.srv };
            c->PSSetShader( g.mask.ms ? g.ps_ms : g.ps, nullptr, 0 );
            c->PSSetConstantBuffers( 0, 1, &g.cb );
            c->PSSetShaderResources( 0, 2, srvs );
            const FLOAT zero[ 4 ]{};
            c->OMSetBlendState( g.blend, zero, 0xffffffffu );
            safe_release( coarse );   // o contexto segura o bind

            ++g.sec_swaps;
            if ( !g.logged_swap )
            {
                g.logged_swap = true;
                diag::writef( diag::level::info, "[glow outline] first compose swap: viewport %.0fx%.0f, silhouette %ux%u%s, blur %ux%u%s",
                              vp.Width, vp.Height, g.mask.w, g.mask.h, g.mask.ms ? " ms" : "", cw, ch, k.p[ 2 ] > 0.5f ? "" : " (no pre-test)" );
            }
        }

        bool any_target_enabled( )
        {
            const auto& cfg = settings::g_esp.m_player.m_glow;
            return cfg.enemy.enabled.value || cfg.enemy_ragdoll.enabled.value || cfg.team.enabled.value || cfg.team_ragdoll.enabled.value
                || cfg.local.enabled.value || cfg.local_ragdoll.enabled.value;
        }

        // Silhueta em resolucao cheia enquanto o outline estiver ligado; devolve o
        // valor original quando desliga.
        void sync_scaledenom( bool want )
        {
            if ( !addresses::globals::cvar ) return;
            const auto cvar = CONVAR( "r_csgo_outline_glow_scaledenom" );
            if ( !cvar ) return;
            if ( want )
            {
                if ( !g.denom_saved )
                {
                    g.denom_original = cvar->m_value.i32;
                    g.denom_saved = true;
                }
                if ( cvar->m_value.i32 != 1 ) cvar->m_value.i32 = 1;
            }
            else if ( g.denom_saved )
            {
                cvar->m_value.i32 = g.denom_original;
                g.denom_saved = false;
            }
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
        ++g.frame;
        g.solid_window = g.blur_window = g.compose_window = g.compose_open = false;   // janela nunca atravessa frame
        g.compose_draws_frame = 0;

        const auto& cfg = settings::g_esp.m_player.m_glow;
        g.style = std::clamp( cfg.style.value, 0, k_style_count - 1 );
        const bool want = g.style != k_style_engine && any_target_enabled( );
        g.thickness = std::clamp( cfg.thickness.value, k_min_thickness, k_max_thickness );
        g.speed = std::clamp( cfg.speed.value, 0.0f, 3.0f );
        {
            // brilho de pico das cores ligadas: o blur guarda cor * cobertura
            float peak = 0.0f;
            const auto take = [ &peak ]( const settings::esp::glow_target& t )
                {
                    if ( !t.enabled.value ) return;
                    const auto c = t.color.value;
                    peak = std::max( { peak, c.r / 255.0f, c.g / 255.0f, c.b / 255.0f } );
                };
            take( cfg.enemy );
            take( cfg.enemy_ragdoll );
            take( cfg.team );
            take( cfg.team_ragdoll );
            take( cfg.local );
            take( cfg.local_ragdoll );
            g.inv_peak = 1.0f / std::max( peak, 0.1f );
        }
        if ( want ) ensure_shaders( );
        g.want = want && !g.failed && g.ps;
        sync_scaledenom( g.want );

        const auto now = std::chrono::steady_clock::now( );
        if ( g.want && now >= g.next_log )
        {
            if ( g.next_log.time_since_epoch( ).count( ) )
                diag::writef( diag::level::info, "[glow outline] 10s: solid %u mask %u blur %u compose %u (draws %u, max/frame %u) swaps %u guard %u stale %u",
                              g.c_solid, g.c_mask, g.c_blur, g.c_compose, g.c_compose_draws, g.compose_draws_max, g.sec_swaps, g.sec_guard, g.c_stale );
            g.next_log = now + std::chrono::seconds( 10 );
            g.sec_swaps = g.sec_guard = 0;
            g.c_solid = g.c_mask = g.c_blur = g.c_compose = g.c_compose_draws = g.c_stale = g.compose_draws_max = 0;
        }
    }

    bool wants_layer_hooks( ) { return g.want; }
    bool wants_draw_hooks( ) { return g.want; }

    void on_layer( layer_kind kind )
    {
        g.solid_window = kind == layer_kind::solid;
        g.blur_window = kind == layer_kind::blur_y;
        g.compose_window = kind == layer_kind::compose;
        g.compose_open = g.compose_window;
        g.c_solid += g.solid_window;
        g.c_compose += g.compose_window;
    }

    void on_before_draw( ID3D11DeviceContext* context )
    {
        if ( !g.want || context != g.immediate || g.swapped ) return;
        if ( g.compose_open && g.compose_draws_frame < 64 )
        {
            ++g.compose_draws_frame;
            ++g.c_compose_draws;
            g.compose_draws_max = std::max( g.compose_draws_max, g.compose_draws_frame );
        }
        if ( g.solid_window )
        {
            if ( g.mask_frame != g.frame )
            {
                capture_mask( context );
                g.c_mask += g.mask_frame == g.frame;
            }
            return;
        }
        if ( g.blur_window )
        {
            g.blur_window = false;
            capture_blur( context );
            g.c_blur += g.blur_frame == g.frame;
            return;
        }
        if ( g.compose_window )
        {
            g.compose_window = false;   // so o 1o draw da layer
            try_swap( context );
        }
    }

    void on_after_draw( ID3D11DeviceContext* context )
    {
        if ( g.swapped && context == g.immediate ) restore( context );
    }

    void on_resize( )
    {
        release_mask( );
        g.blur_res = nullptr;
        g.blur_frame = 0;
    }

    void shutdown( )
    {
        if ( g.swapped && g.immediate ) restore( g.immediate );
        sync_scaledenom( false );
        release_mask( );
        safe_release( g.ps );
        safe_release( g.ps_ms );
        safe_release( g.cb );
        safe_release( g.blend );
        g.tried = g.failed = false;
        g.want = false;
        g.blur_res = nullptr;
        g.device = nullptr;
        g.immediate = nullptr;
    }

} // namespace features::esp::glow_outline
