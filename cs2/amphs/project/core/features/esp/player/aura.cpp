// Aura em volta da silhueta (fire/spirit/lightning/rainbow/void). Visao geral em
// ../aura.hpp.
#include <pch/pch.hpp>
#include <core/player_list.hpp>
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/diag.hpp>
#include <protection/game_addresses.hpp>
#include <core/features/esp/aura.hpp>
#include <core/features/world/impl/postfx/postfx_depth.hpp>
#include "../primitive_buffer.hpp"

#include <d3dcompiler.h>

namespace features::esp::aura {

    namespace {

        namespace depth = features::world::postfx_depth;

        // Um fonte, varios pontos de entrada (todos os PS so leem SV_Position:
        // casam com qualquer VS, inclusive os do motor no draw desviado).
        constexpr char k_hlsl[ ] = R"(
cbuffer amphs_aura : register(b0)
{
    float4 k_map;     // uv do backbuffer -> uv da mascara: m = uv * xy + zw
    float4 k_screen;  // xy 1/backbuffer, zw backbuffer
    float4 k_mask;    // xy mascara (texels), zw campo (texels)
    float4 k_fmap;    // xy uv da mascara -> uv do campo, z px (base 1080p) por texel do campo, w eixo do passe (0 x, 1 y)
    float4 k_style;   // x estilo, y tempo, z alcance W (texels do campo), w intensidade
    float4 k_color;   // rgb cor custom, a = usa a cor custom
    float4 k_misc;    // x pixel de HUD protegido (1 = ha copia pre-HUD)
    float4 k_trail;   // x dt (s), y vida da densidade (s), z vida do aro (s), w 1 = rastro anterior valido
    float4 k_flow;    // x subida (px 1080p/s), y turbulencia (px 1080p/s), zw tamanho do rastro (texels)
    float4 k_pad;
};

Texture2D<float4> t_src : register(t0);       // mascara (comp/down) ou campo (dist)
Texture2D<float4> t_field : register(t1);     // campo de distancia 1/4
Texture2D<float4> t_present : register(t2);   // backbuffer do Present (cru)
Texture2D<float4> t_hudref : register(t3);    // copia pre-HUD (postfx_depth)
Texture2D<float4> t_trail : register(t4);     // rastro (meia res; r densidade, g aro)
SamplerState s_lin : register(s0);
SamplerState s_pt : register(s1);

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// Draw desviado do motor: r = cobertura, g = escala do alvo. SV_Position.w = w
// de clip (distancia ao longo do forward): viewmodel ~5..40, player perto ~100+.
float4 ps_mask(float4 pos : SV_Position) : SV_Target0
{
    return float4(1.0, saturate(160.0 / max(pos.w, 1.0)), 0.0, 1.0);
}

// Mesma coisa com folga no z-test: o passe translucido do viewmodel nao bate exato
// com a profundidade da arma opaca perto da camera (10-21: so luneta/cano entravam;
// sem z-test entrava geometria escondida). O z sai empurrado pra camera (3% no
// viewmodel, 0.2% no resto). AMPHS_REVERSED: z maior = mais perto.
struct mask_out { float4 c : SV_Target0; float z : SV_Depth; };
mask_out ps_mask_biased(float4 pos : SV_Position)
{
    mask_out o;
    o.c = float4(1.0, saturate(160.0 / max(pos.w, 1.0)), 0.0, 1.0);
    float k = pos.w < 60.0 ? 0.03 : 0.002;
#ifdef AMPHS_REVERSED
    o.z = saturate(pos.z * (1.0 + k));
#else
    o.z = saturate(pos.z * (1.0 - k));
#endif
    return o;
}

// mascara -> 1/4 (max 4x4: arma fina sobrevive)
float4 ps_down(float4 pos : SV_Position) : SV_Target0
{
    int2 base = int2(pos.xy) * 4;
    int2 lim = int2(k_mask.xy) - 1;
    float cov = 0.0, sc = 0.0;
    [unroll] for (int y = 0; y < 4; ++y)
    {
        [unroll] for (int x = 0; x < 4; ++x)
        {
            float4 v = t_src.Load(int3(min(base + int2(x, y), lim), 0));
            if (v.r > cov) { cov = v.r; sc = v.g; }
        }
    }
    float inside = saturate(cov * 2.0);
    return float4(inside, inside > 0.0 ? sc : 0.0, 0.0, 0.0);
}

// Transformada de distancia separavel: max(v - i^2/W^2) em x, depois em y =>
// 1 - d^2/W^2 (d euclidiana ate o texel de silhueta mais perto). g = escala dele.
float4 ps_dist(float4 pos : SV_Position) : SV_Target0
{
    int2 p = int2(pos.xy);
    int2 dir = k_fmap.w > 0.5 ? int2(0, 1) : int2(1, 0);
    int2 lim = int2(k_mask.zw) - 1;
    int w = (int)k_style.z;
    float inv = 1.0 / (k_style.z * k_style.z);
    float best = 0.0, bs = 0.0;
    [loop] for (int i = -w; i <= w; ++i)
    {
        float2 s = t_src.Load(int3(clamp(p + dir * i, int2(0, 0), lim), 0)).rg;
        float v = s.r - (float)(i * i) * inv;
        if (v > best) { best = v; bs = s.g; }
    }
    return float4(best, bs, 0.0, 0.0);
}

static float g_R;       // alcance maximo (px base 1080p)
static float2 g_q2m;    // px base 1080p -> uv da mascara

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

float cov_at(float2 m) { return t_src.SampleLevel(s_lin, m, 0).r; }

// distancia (px base 1080p) ate a silhueta mais perto + escala dela
float dist_at(float2 m, out float sc)
{
    float4 f = t_field.SampleLevel(s_lin, m * k_fmap.xy, 0);
    sc = saturate(f.g);
    return f.r > 0.0 ? sqrt(saturate(1.0 - f.r)) * g_R : g_R * 2.0;
}

// alvo longe (escala pequena) = aura mais curta
float reach_of(float sc) { return g_R * lerp(0.3, 1.0, sc); }

// contorno nitido em resolucao cheia: maior cobertura num anel de raio r px
float ring(float2 m, float r)
{
    float2 o = r * g_q2m;
    float c = 0.0;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float a = i * 0.7853982;
        c = max(c, cov_at(m + float2(cos(a), sin(a)) * o));
    }
    return c;
}

// Rastro persistente (meia res, espaco da mascara): a aura sai da silhueta,
// sobe com turbulencia e decai devagar. Arma mexendo/trocando = o rastro (e o
// contorno fantasma) fica pra tras, como no video de referencia.
//   r = densidade (faixa perto da silhueta + interior), g = aro nitido
float4 ps_trail(float4 pos : SV_Position) : SV_Target0
{
    float2 m = pos.xy / k_flow.zw;
    float2 pxm = k_mask.xy * k_fmap.z * 0.25;   // px 1080p por uv da mascara
    g_R = k_style.z * k_fmap.z;
    g_q2m = 1.0 / pxm;
    float2 q = m * pxm;
    float t = k_style.y;
    float dt = k_trail.x;
    float2 tq = q * 0.006;
    float2 turb = float2(fbm(tq + float2(0.0, t * 0.35)), fbm(tq + float2(13.7, -t * 0.3))) * 2.0 - 0.94;
    float2 vel = float2(turb.x * k_flow.y, -k_flow.x + turb.y * k_flow.y * 0.5);
    float2 prev = 0.0;
    if (k_trail.w > 0.5)
    {
        prev.x = t_trail.SampleLevel(s_lin, m - vel * dt * g_q2m, 0).r;
        prev.y = t_trail.SampleLevel(s_lin, m - turb * (k_flow.y * 0.15 * dt) * g_q2m, 0).g;
    }
    float sc;
    float d = dist_at(m, sc);
    float cov = cov_at(m);
    float emit_d = pow(saturate(1.0 - d / (reach_of(sc) * 0.35)), 1.5);
    float emit_e = saturate(ring(m, 2.0) * 2.0 - 0.3) * (1.0 - saturate(cov * 2.0));
    float kd = exp(-dt / max(k_trail.y, 0.01));
    float ke = exp(-dt / max(k_trail.z, 0.01));
    return float4(max(prev.x * kd, emit_d), max(prev.y * ke, emit_e), 0.0, 1.0);
}

// linhas de contorno onduladas (curvas de nivel da distancia)
float contour(float d, float spacing, float t, float wobble, float2 q, float sharp)
{
    float w = d / spacing - t + (fbm(q * 0.012 + float2(0.0, t * 0.35)) - 0.5) * wobble;
    return pow(1.0 - abs(frac(w) - 0.5) * 2.0, sharp);
}

// Cada estilo: rgb + alpha (nao pre-multiplicado). H = 1 na silhueta, 0 no alcance;
// D/E = rastro (densidade/aro); rim = aro nitido de agora; cov = dentro do modelo.
float4 st_fire(float2 q, float t, float d, float H, float D, float E, float rim, float cov)
{
    float n = fbm(float2(q.x * 0.02, q.y * 0.008 + t * 1.6));          // estrias verticais subindo
    float flame = saturate(D * 1.5 - (1.0 - n) * 0.75);
    float lines = contour(d, 15.0, t * 1.4, 3.0, q, 8.0) * pow(H, 1.1);
    float fill = H * H * 0.38;
    float3 c = lerp(float3(1.0, 0.55, 0.08), float3(1.0, 0.88, 0.42), saturate(flame * 1.5 + lines * 0.5));
    c = lerp(c, float3(1.0, 0.98, 0.86), saturate(saturate(flame * 2.0 - 1.2) + rim * 0.6));
    float a = max(max(flame * 0.8, lines * 0.6), max(fill, rim));
    return float4(c * 1.1, a * lerp(1.0, 0.12, cov));
}

float4 st_spirit(float2 q, float t, float d, float H, float D, float E, float rim, float cov)
{
    float s1 = fbm(float2(q.x * 0.016, q.y * 0.009 - t * 0.45));
    float s2 = fbm(float2(q.x * 0.04, q.y * 0.02 - t * 0.8) + 5.0);
    float wisp = saturate(D * 1.3) * smoothstep(0.36, 0.78, s1 * 0.75 + s2 * 0.35);
    float3 c = lerp(float3(0.62, 0.8, 1.0), float3(1.0, 1.0, 1.0), saturate(wisp * 1.5 + rim));
    float a = max(max(wisp * 0.85, pow(H, 2.5) * 0.22), rim * 0.9);
    return float4(c, a * lerp(1.0, 0.12, cov));
}

float4 st_lightning(float2 q, float t, float d, float H, float D, float E, float rim, float cov)
{
    float tt = floor(t * 16.0) / 16.0;                                   // pula em degraus
    float out_ = 1.0 - saturate(cov * 2.0);
    // contorno fantasma (rastro do aro), tremido
    float ghost = pow(saturate(E), 2.2) * (0.7 + 0.3 * vnoise(q * 0.05 + tt * 9.0));
    // linhas de campo finas em volta
    float ripple = contour(d, 9.0, t * 0.8, 1.2, q + tt * 40.0, 14.0) * H * H * 0.6;
    // arcos violeta perto (e por cima) da silhueta
    float r = abs(fbm(q * 0.022 + float2(tt * 5.1, -tt * 3.7)) - 0.5);
    float arc = saturate(1.0 - r / 0.01) * smoothstep(0.3, 0.9, max(H, cov)) * step(0.3, vnoise(q * 0.01 + tt * 4.0));
    float glow = pow(H, 6.0) * 0.55;                                     // brilho azul colado no contorno
    float3 c = lerp(float3(0.88, 0.94, 1.0), float3(0.68, 0.48, 1.0), saturate(arc - ghost - rim));
    c = lerp(float3(0.45, 0.65, 1.0), c, saturate(max(max(ghost, ripple), max(arc, rim)) * 2.0));
    float a = max(max(max(ghost, ripple), glow) * out_, max(arc * 0.9, rim));
    return float4(c * 1.2, a);
}

float4 st_rainbow(float2 q, float t, float d, float H, float D, float E, float rim, float cov)
{
    float n = fbm(float2(q.x * 0.03, q.y * 0.01 + t * 1.2));
    float plume = saturate(D * 1.4 - (1.0 - n) * 0.6);
    float3 c = hue3(frac(t * 0.2 + q.y * 0.0008 + D * 0.25));
    c = lerp(c, 1.0, saturate(rim * 0.25 + saturate(plume * 2.0 - 1.4)));
    float a = max(max(plume * 0.75, H * H * 0.3), rim);
    return float4(c * 1.15, a * lerp(1.0, 0.12, cov));
}

float4 st_void(float2 q, float t, float d, float H, float D, float E, float rim, float cov)
{
    float n = fbm(q * 0.01 + float2(cos(t * 0.25), sin(t * 0.25)) * 1.5 + float2(0.0, t * 0.3));
    float haze = pow(H, 1.6) * 0.5 + D * 0.4 * n;
    float3 c = lerp(float3(0.28, 0.06, 0.5), float3(0.72, 0.32, 1.0), saturate(H * 1.2));
    c = lerp(c, float3(1.0, 0.58, 1.0), rim);
    float a = max(saturate(haze), rim * 0.85);
    return float4(c, a * lerp(1.0, 0.12, cov));
}

float4 ps_comp(float4 pos : SV_Position) : SV_Target0
{
    float2 uv = pos.xy * k_screen.xy;
    float2 m = uv * k_map.xy + k_map.zw;
    float2 q = pos.xy * (1080.0 * k_screen.y);
    g_R = k_style.z * k_fmap.z;
    g_q2m = (k_screen.w / 1080.0) * k_screen.xy * k_map.xy;

    float sc;
    float d = dist_at(m, sc);
    float4 tr = t_trail.SampleLevel(s_lin, m, 0);
    if (d >= g_R * 1.05 && tr.r < 0.004 && tr.g < 0.004) discard;     // longe e sem rastro

    if (k_misc.x > 0.5)
    {
        float3 dh = abs(t_present.Load(int3(pos.xy, 0)).rgb - t_hudref.SampleLevel(s_pt, uv, 0).rgb);
        if (max(dh.r, max(dh.g, dh.b)) > 1.5 / 255.0) discard;         // pixel de HUD fica intacto
    }

    int st = (int)(k_style.x + 0.5);
    float t = k_style.y;
    float cov = cov_at(m);
    float H = saturate(1.0 - d / reach_of(sc));
    float rim = saturate(ring(m, (st == 3 ? 2.8 : (st == 2 ? 2.2 : 1.8)) * lerp(0.55, 1.0, sc)) * 2.0 - 0.2) * (1.0 - saturate(cov * 2.0));
    float4 r;
    float occl;   // quanto a aura cobre o fundo (resto soma: brilho)
    [branch] if (st == 0) { r = st_fire(q, t, d, H, tr.r, tr.g, rim, cov); occl = 0.5; }
    else if (st == 1) { r = st_spirit(q, t, d, H, tr.r, tr.g, rim, cov); occl = 0.6; }
    else if (st == 2) { r = st_lightning(q, t, d, H, tr.r, tr.g, rim, cov); occl = 0.3; }
    else if (st == 3) { r = st_rainbow(q, t, d, H, tr.r, tr.g, rim, cov); occl = 0.5; }
    else { r = st_void(q, t, d, H, tr.r, tr.g, rim, cov); occl = 0.55; }
    float a = saturate(r.a * k_style.w);
    if (a <= 0.002) discard;
    float3 c = r.rgb;
    if (k_color.a > 0.5)
    {
        // cor custom: mantem o brilho do estilo, troca o tom (miolo quente clareia)
        float l = max(c.r, max(c.g, c.b));
        c = lerp(k_color.rgb * l, l, saturate((l - 0.9) * 2.5) * 0.6);
    }
    return float4(c * a, saturate(a * occl));
}
)";

        struct constants
        {
            float map[ 4 ];
            float screen[ 4 ];
            float mask[ 4 ];
            float fmap[ 4 ];
            float style[ 4 ];
            float color[ 4 ];
            float misc[ 4 ];
            float trail[ 4 ];
            float flow[ 4 ];
            float pad[ 4 ];
        };
        static_assert( sizeof( constants ) == 160 );

        // Rastro por estilo: subida/turbulencia em px (1080p, size 1) por segundo e
        // vida (s) da densidade e do aro. Ordem = estilos.
        struct flow_preset { float rise, turb, life_d, life_e; };
        constexpr flow_preset k_flow[ k_style_count ]{
            { 320.0f, 120.0f, 0.55f, 0.12f },   // fire: labaredas altas
            { 140.0f, 160.0f, 1.10f, 0.25f },   // spirit: mechas lentas, longas
            {   0.0f,  30.0f, 0.20f, 0.60f },   // lightning: contorno fantasma parado
            { 360.0f,  90.0f, 0.60f, 0.15f },   // rainbow: plumas
            {  60.0f,  70.0f, 0.90f, 0.20f },   // void: nevoa
        };

        constexpr float k_base_reach{ 150.0f };     // alcance da aura em px (1080p), size = 1
        constexpr int k_max_window{ 80 };          // texels do campo por lado no passe de distancia
        constexpr float k_min_scene_width{ 0.45f };// DSV menor que isso (fracao do backbuffer) = outra view

        template <typename T>
        void safe_release( T*& p )
        {
            if ( p )
            {
                p->Release( );
                p = nullptr;
            }
        }

        struct target_tex
        {
            ID3D11Texture2D* tex{};
            ID3D11RenderTargetView* rtv{};
            ID3D11ShaderResourceView* srv{};
            UINT w{}, h{}, count{}, quality{};

            void release( )
            {
                safe_release( srv );
                safe_release( rtv );
                safe_release( tex );
                w = h = count = quality = 0;
            }
        };

        struct state
        {
            ID3D11Device* device{};
            ID3D11DeviceContext* immediate{};
            bool tried{};
            bool failed{};

            ID3D11VertexShader* vs{};
            ID3D11PixelShader* ps_mask{};
            ID3D11PixelShader* ps_mask_rev{};   // folga de z, reversed-Z (GREATER*)
            ID3D11PixelShader* ps_mask_std{};   // folga de z, Z normal (LESS*)
            ID3D11PixelShader* ps_down{};
            ID3D11PixelShader* ps_dist{};
            ID3D11PixelShader* ps_comp{};
            ID3D11PixelShader* ps_trail{};
            ID3D11Buffer* cb{};
            ID3D11SamplerState* samp_lin{};
            ID3D11SamplerState* samp_pt{};
            ID3D11RasterizerState* rs{};
            ID3D11BlendState* mask_blend{};
            ID3D11BlendState* comp_blend{};

            target_tex mask{};          // RT do desvio (tamanho/MSAA do DSV da cena)
            target_tex resolved{};      // mascara sem MSAA (so com MSAA)
            target_tex field[ 2 ]{};    // campo 1/4, R16G16F (ping-pong)
            target_tex present{};       // copia do backbuffer (pixel de HUD)
            target_tex trail[ 2 ]{};    // rastro meia res, RGBA16F (ping-pong entre frames)
            int trail_cur{};
            std::uint64_t trail_frame{};   // ultimo frame que escreveu o rastro
            float frame_dt{};

            bool want{};                // aura ligada (Present)
            std::uint64_t frame{ 1 };
            std::uint64_t mask_frame{};
            D3D11_VIEWPORT mask_vp{};
            UINT bb_w{}, bb_h{};

            // marcador ligado (hook de SRV)
            bool bound{};
            unsigned reg{ ~0u };
            const void* owner_ps{};

            // draw desviado
            bool swapped{};
            ID3D11RenderTargetView* saved_rtv[ D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ]{};
            ID3D11DepthStencilView* saved_dsv{};
            ID3D11PixelShader* saved_ps{};
            ID3D11BlendState* saved_blend{};
            FLOAT saved_factor[ 4 ]{};
            UINT saved_sample_mask{};

            float anim_time{};
            std::chrono::steady_clock::time_point last_present{};

            // diagnostico
            bool logged_shaders{};
            bool logged_redirect{};
            bool logged_compose{};
            bool logged_mask_fail{};
            unsigned sec_binds{}, sec_redirect{}, sec_suppress{}, sec_compose{};
            std::chrono::steady_clock::time_point next_log{};
        } g{};

        // ── classificacao (workers) ─────────────────────────────────────────

        std::uint32_t entity_hash( std::uintptr_t entity )
        {
            char name[ 128 ]{};
            return memory::safe_string( systems::g_entities.get_schema_name( entity ), name, sizeof( name ) ) ? fnv1a::runtime_hash( name ) : 0u;
        }

        // Primeiro ancestral (no de cena) com entidade: o owner dele e o hash da classe.
        // Os nos intermediarios de bone-merge nao tem owner, por isso o loop.
        std::uintptr_t owning_ancestor( std::uintptr_t entity, std::uint32_t& hash, int max_hops )
        {
            hash = 0;
            auto node = memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
            for ( int guard = 0; node && guard < max_hops; ++guard )
            {
                node = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CGameSceneNode", "m_pParent"_hash ) ).value_or( 0 );
                if ( !node ) return 0;
                const auto owner = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CGameSceneNode", "m_pOwner"_hash ) ).value_or( 0 );
                if ( !owner || owner < 0x10000 ) continue;
                hash = entity_hash( owner );
                return owner;
            }
            return 0;
        }

        // ── recursos D3D (thread de render) ─────────────────────────────────

        DXGI_FORMAT typed( DXGI_FORMAT f )
        {
            switch ( f )
            {
            case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
            case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
            case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
            case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
            default: return f;
            }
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

        bool view_desc( ID3D11View* view, D3D11_TEXTURE2D_DESC& out )
        {
            if ( !view ) return false;
            ID3D11Resource* res{};
            view->GetResource( &res );
            const bool ok = texture_desc( res, out );
            safe_release( res );
            return ok;
        }

        bool make_target( target_tex& t, UINT w, UINT h, DXGI_FORMAT fmt, UINT count, UINT quality, bool rtv, bool srv )
        {
            t.release( );
            D3D11_TEXTURE2D_DESC td{};
            td.Width = w;
            td.Height = h;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = fmt;
            td.SampleDesc.Count = count;
            td.SampleDesc.Quality = quality;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = ( rtv ? D3D11_BIND_RENDER_TARGET : 0u ) | ( srv ? D3D11_BIND_SHADER_RESOURCE : 0u );
            bool ok = SUCCEEDED( g.device->CreateTexture2D( &td, nullptr, &t.tex ) ) && t.tex;
            if ( ok && rtv ) ok = SUCCEEDED( g.device->CreateRenderTargetView( t.tex, nullptr, &t.rtv ) );
            if ( ok && srv ) ok = SUCCEEDED( g.device->CreateShaderResourceView( t.tex, nullptr, &t.srv ) );
            if ( !ok )
            {
                t.release( );
                return false;
            }
            t.w = w;
            t.h = h;
            t.count = count;
            t.quality = quality;
            return true;
        }

        void release_textures( )
        {
            g.mask.release( );
            g.resolved.release( );
            g.field[ 0 ].release( );
            g.field[ 1 ].release( );
            g.present.release( );
            g.trail[ 0 ].release( );
            g.trail[ 1 ].release( );
            g.trail_frame = 0;
            g.mask_frame = 0;
        }

        void ensure_shaders( )
        {
            if ( g.tried || !g.device ) return;
            g.tried = true;
            auto dll = manual_resolver::get_module( L"d3dcompiler_47.dll" );
            const auto compile = dll ? reinterpret_cast< decltype( &D3DCompile ) >( manual_resolver::get_proc( dll, "D3DCompile" ) ) : nullptr;
            const bool sm5 = g.device->GetFeatureLevel( ) >= D3D_FEATURE_LEVEL_11_0;

            const auto blob = [ & ]( const char* entry, const char* target, const D3D_SHADER_MACRO* defines = nullptr ) -> ID3DBlob*
                {
                    ID3DBlob* code{};
                    ID3DBlob* errors{};
                    const bool ok = compile && SUCCEEDED( compile( k_hlsl, sizeof( k_hlsl ) - 1, "amphs_aura", defines, nullptr, entry, target,
                                                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors ) ) && code;
                    if ( !ok )
                    {
                        diag::writef( diag::level::warning, "[aura] %s FAILED%s%s", entry, errors ? ": " : "",
                                      errors ? static_cast< const char* >( errors->GetBufferPointer( ) ) : "" );
                        safe_release( code );
                    }
                    safe_release( errors );
                    return code;
                };
            const auto pixel = [ & ]( const char* entry, ID3D11PixelShader** out, const D3D_SHADER_MACRO* defines = nullptr ) -> bool
                {
                    auto* code = blob( entry, sm5 ? "ps_5_0" : "ps_4_1", defines );
                    const bool ok = code && SUCCEEDED( g.device->CreatePixelShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, out ) );
                    safe_release( code );
                    return ok;
                };

            bool ok = true;
            if ( auto* code = blob( "vs_main", sm5 ? "vs_5_0" : "vs_4_1" ) )
            {
                ok = SUCCEEDED( g.device->CreateVertexShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &g.vs ) );
                code->Release( );
            }
            else
                ok = false;
            ok = pixel( "ps_mask", &g.ps_mask ) && ok;
            {
                // sem as variantes com folga cai no ps_mask (z-test exato)
                const D3D_SHADER_MACRO rev[ ]{ { "AMPHS_REVERSED", "1" }, { nullptr, nullptr } };
                (void) pixel( "ps_mask_biased", &g.ps_mask_rev, rev );
                (void) pixel( "ps_mask_biased", &g.ps_mask_std );
            }
            ok = ok && pixel( "ps_down", &g.ps_down ) && pixel( "ps_dist", &g.ps_dist ) && pixel( "ps_comp", &g.ps_comp ) && pixel( "ps_trail", &g.ps_trail );

            if ( ok )
            {
                D3D11_BUFFER_DESC bd{};
                bd.Usage = D3D11_USAGE_DYNAMIC;
                bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                bd.ByteWidth = sizeof( constants );
                ok = SUCCEEDED( g.device->CreateBuffer( &bd, nullptr, &g.cb ) );

                D3D11_SAMPLER_DESC sd{};
                sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                sd.MaxLOD = D3D11_FLOAT32_MAX;
                ok = ok && SUCCEEDED( g.device->CreateSamplerState( &sd, &g.samp_lin ) );
                sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
                ok = ok && SUCCEEDED( g.device->CreateSamplerState( &sd, &g.samp_pt ) );

                D3D11_RASTERIZER_DESC rd{};
                rd.FillMode = D3D11_FILL_SOLID;
                rd.CullMode = D3D11_CULL_NONE;
                rd.DepthClipEnable = TRUE;
                ok = ok && SUCCEEDED( g.device->CreateRasterizerState( &rd, &g.rs ) );

                // mascara: max por canal (cobertura e escala do mais perto)
                D3D11_BLEND_DESC bm{};
                auto& m = bm.RenderTarget[ 0 ];
                m.BlendEnable = TRUE;
                m.SrcBlend = m.DestBlend = D3D11_BLEND_ONE;
                m.BlendOp = D3D11_BLEND_OP_MAX;
                m.SrcBlendAlpha = m.DestBlendAlpha = D3D11_BLEND_ONE;
                m.BlendOpAlpha = D3D11_BLEND_OP_MAX;
                m.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                ok = ok && SUCCEEDED( g.device->CreateBlendState( &bm, &g.mask_blend ) );

                // composicao: pre-multiplicado, alpha do backbuffer intacto
                D3D11_BLEND_DESC bc{};
                auto& c = bc.RenderTarget[ 0 ];
                c.BlendEnable = TRUE;
                c.SrcBlend = D3D11_BLEND_ONE;
                c.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
                c.BlendOp = D3D11_BLEND_OP_ADD;
                c.SrcBlendAlpha = D3D11_BLEND_ZERO;
                c.DestBlendAlpha = D3D11_BLEND_ONE;
                c.BlendOpAlpha = D3D11_BLEND_OP_ADD;
                c.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                ok = ok && SUCCEEDED( g.device->CreateBlendState( &bc, &g.comp_blend ) );
            }

            // ps_mask sozinho ja basta pra suprimir o draw do marcador (nunca laranja na cena)
            g.failed = !ok;
            diag::writef( ok ? diag::level::info : diag::level::warning, "[aura] shaders %s (mask PS %s)", ok ? "ready" : "FAILED",
                          g.ps_mask ? "ok" : "missing" );
        }

        void release_shaders( )
        {
            safe_release( g.vs );
            safe_release( g.ps_mask );
            safe_release( g.ps_mask_rev );
            safe_release( g.ps_mask_std );
            safe_release( g.ps_down );
            safe_release( g.ps_dist );
            safe_release( g.ps_comp );
            safe_release( g.ps_trail );
            safe_release( g.cb );
            safe_release( g.samp_lin );
            safe_release( g.samp_pt );
            safe_release( g.rs );
            safe_release( g.mask_blend );
            safe_release( g.comp_blend );
            g.tried = g.failed = false;
        }

        // RT do desvio pro draw atual: mascara do tamanho/MSAA do DSV ligado.
        // nullptr = suprimir (draw sem RT).
        ID3D11RenderTargetView* redirect_target( ID3D11DeviceContext* c )
        {
            if ( !g.want || g.failed || !g.ps_mask || !g.saved_rtv[ 0 ] ) return nullptr;   // sem RT = passe de depth/sombra
            D3D11_TEXTURE2D_DESC td{};
            if ( !( g.saved_dsv ? view_desc( g.saved_dsv, td ) : view_desc( g.saved_rtv[ 0 ], td ) ) ) return nullptr;
            if ( g.bb_w && static_cast< float >( td.Width ) < static_cast< float >( g.bb_w ) * k_min_scene_width ) return nullptr;

            const bool same = g.mask.tex && g.mask.w == td.Width && g.mask.h == td.Height && g.mask.count == td.SampleDesc.Count
                           && g.mask.quality == td.SampleDesc.Quality;
            if ( !same )
            {
                if ( g.mask_frame == g.frame ) return nullptr;   // outra cena no mesmo frame: fica a primeira
                const bool ms = td.SampleDesc.Count > 1;
                if ( !make_target( g.mask, td.Width, td.Height, DXGI_FORMAT_R8G8B8A8_UNORM, td.SampleDesc.Count, td.SampleDesc.Quality, true, !ms ) )
                {
                    if ( !g.logged_mask_fail )
                    {
                        g.logged_mask_fail = true;
                        diag::writef( diag::level::warning, "[aura] mask %ux%u x%u q%u could not be created", td.Width, td.Height,
                                      td.SampleDesc.Count, td.SampleDesc.Quality );
                    }
                    return nullptr;
                }
                g.resolved.release( );
                g.field[ 0 ].release( );
                g.field[ 1 ].release( );
                g.trail[ 0 ].release( );
                g.trail[ 1 ].release( );
                diag::writef( diag::level::info, "[aura] mask %ux%u x%u (depth %s)", td.Width, td.Height, td.SampleDesc.Count, g.saved_dsv ? "bound" : "none" );
            }
            if ( g.mask_frame != g.frame )
            {
                const FLOAT zero[ 4 ]{};
                c->ClearRenderTargetView( g.mask.rtv, zero );
                g.mask_frame = g.frame;
                UINT n = 1;
                c->RSGetViewports( &n, &g.mask_vp );
                if ( !n || g.mask_vp.Width < 1.0f || g.mask_vp.Height < 1.0f )
                    g.mask_vp = D3D11_VIEWPORT{ 0.0f, 0.0f, static_cast< float >( td.Width ), static_cast< float >( td.Height ), 0.0f, 1.0f };
            }
            return g.mask.rtv;
        }

        // PS da mascara pela comparacao de depth do motor neste draw: folga pra camera
        // na direcao certa (reversed-Z ou nao); sem z-test = PS normal.
        ID3D11PixelShader* mask_shader( ID3D11DeviceContext* c )
        {
            ID3D11DepthStencilState* dss{};
            UINT ref{};
            c->OMGetDepthStencilState( &dss, &ref );
            D3D11_DEPTH_STENCIL_DESC d{};
            if ( dss )
            {
                dss->GetDesc( &d );
                dss->Release( );
            }
            else
            {
                d.DepthEnable = TRUE;
                d.DepthFunc = D3D11_COMPARISON_LESS;   // estado default do D3D11
            }
            if ( !d.DepthEnable || !g.saved_dsv ) return g.ps_mask;
            if ( ( d.DepthFunc == D3D11_COMPARISON_GREATER || d.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL ) && g.ps_mask_rev )
                return g.ps_mask_rev;
            if ( ( d.DepthFunc == D3D11_COMPARISON_LESS || d.DepthFunc == D3D11_COMPARISON_LESS_EQUAL ) && g.ps_mask_std )
                return g.ps_mask_std;
            return g.ps_mask;
        }

        void restore_draw( ID3D11DeviceContext* c )
        {
            {
                depth::internal_scope internal{};
                c->OMSetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, g.saved_rtv, g.saved_dsv );
            }
            c->PSSetShader( g.saved_ps, nullptr, 0 );
            c->OMSetBlendState( g.saved_blend, g.saved_factor, g.saved_sample_mask );
            for ( auto*& r : g.saved_rtv ) safe_release( r );
            safe_release( g.saved_dsv );
            safe_release( g.saved_ps );
            safe_release( g.saved_blend );
            g.swapped = false;
        }

        // ── composicao (Present) ────────────────────────────────────────────

        struct present_state
        {
            ID3D11RenderTargetView* rtv{};
            ID3D11DepthStencilView* dsv{};
            D3D11_VIEWPORT vp[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{};
            UINT vp_count{ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE };
            ID3D11RasterizerState* rs{};
            ID3D11VertexShader* vs{};
            ID3D11PixelShader* ps{};
            ID3D11GeometryShader* gs{};
            ID3D11HullShader* hs{};
            ID3D11DomainShader* ds{};
            ID3D11ShaderResourceView* srv[ 5 ]{};
            ID3D11SamplerState* samp[ 2 ]{};
            ID3D11Buffer* cb{};
            ID3D11InputLayout* il{};
            D3D11_PRIMITIVE_TOPOLOGY topo{};
            ID3D11BlendState* blend{};
            FLOAT factor[ 4 ]{};
            UINT sample_mask{};
            ID3D11DepthStencilState* dss{};
            UINT stencil_ref{};
        };

        void save_present( ID3D11DeviceContext* c, present_state& s )
        {
            c->OMGetRenderTargets( 1, &s.rtv, &s.dsv );
            c->RSGetViewports( &s.vp_count, s.vp );
            c->RSGetState( &s.rs );
            c->VSGetShader( &s.vs, nullptr, nullptr );
            c->PSGetShader( &s.ps, nullptr, nullptr );
            c->GSGetShader( &s.gs, nullptr, nullptr );
            c->HSGetShader( &s.hs, nullptr, nullptr );
            c->DSGetShader( &s.ds, nullptr, nullptr );
            c->PSGetShaderResources( 0, 5, s.srv );
            c->PSGetSamplers( 0, 2, s.samp );
            c->PSGetConstantBuffers( 0, 1, &s.cb );
            c->IAGetInputLayout( &s.il );
            c->IAGetPrimitiveTopology( &s.topo );
            c->OMGetBlendState( &s.blend, s.factor, &s.sample_mask );
            c->OMGetDepthStencilState( &s.dss, &s.stencil_ref );
        }

        void restore_present( ID3D11DeviceContext* c, present_state& s )
        {
            ID3D11ShaderResourceView* nulls[ 5 ]{};
            c->PSSetShaderResources( 0, 5, nulls );
            c->OMSetRenderTargets( 1, &s.rtv, s.dsv );
            if ( s.vp_count ) c->RSSetViewports( s.vp_count, s.vp );
            c->RSSetState( s.rs );
            c->VSSetShader( s.vs, nullptr, 0 );
            c->PSSetShader( s.ps, nullptr, 0 );
            c->GSSetShader( s.gs, nullptr, 0 );
            c->HSSetShader( s.hs, nullptr, 0 );
            c->DSSetShader( s.ds, nullptr, 0 );
            c->PSSetShaderResources( 0, 5, s.srv );
            c->PSSetSamplers( 0, 2, s.samp );
            c->PSSetConstantBuffers( 0, 1, &s.cb );
            c->IASetInputLayout( s.il );
            c->IASetPrimitiveTopology( s.topo );
            c->OMSetBlendState( s.blend, s.factor, s.sample_mask );
            c->OMSetDepthStencilState( s.dss, s.stencil_ref );
            safe_release( s.rtv );
            safe_release( s.dsv );
            safe_release( s.rs );
            safe_release( s.vs );
            safe_release( s.ps );
            safe_release( s.gs );
            safe_release( s.hs );
            safe_release( s.ds );
            for ( auto*& v : s.srv ) safe_release( v );
            for ( auto*& v : s.samp ) safe_release( v );
            safe_release( s.cb );
            safe_release( s.il );
            safe_release( s.blend );
            safe_release( s.dss );
        }

        bool write_constants( ID3D11DeviceContext* c, const constants& k )
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            if ( FAILED( c->Map( g.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m ) ) ) return false;
            std::memcpy( m.pData, &k, sizeof( k ) );
            c->Unmap( g.cb, 0 );
            return true;
        }

        void pass( ID3D11DeviceContext* c, ID3D11RenderTargetView* rtv, UINT w, UINT h, ID3D11PixelShader* ps,
                   ID3D11ShaderResourceView* const* srvs, UINT srv_count, ID3D11BlendState* blend )
        {
            ID3D11ShaderResourceView* nulls[ 5 ]{};
            c->PSSetShaderResources( 0, 5, nulls );   // nada de entrada que vire saida
            c->OMSetRenderTargets( 1, &rtv, nullptr );
            D3D11_VIEWPORT vp{ 0.0f, 0.0f, static_cast< float >( w ), static_cast< float >( h ), 0.0f, 1.0f };
            c->RSSetViewports( 1, &vp );
            c->PSSetShader( ps, nullptr, 0 );
            c->PSSetShaderResources( 0, srv_count, srvs );
            const FLOAT zero[ 4 ]{};
            c->OMSetBlendState( blend, zero, 0xffffffffu );
            c->Draw( 3, 0 );
        }

        void compose( ID3D11Device* device, ID3D11DeviceContext* c, ID3D11Texture2D* back_buffer, ID3D11RenderTargetView* rtv )
        {
            D3D11_TEXTURE2D_DESC bb{};
            back_buffer->GetDesc( &bb );
            g.bb_w = bb.Width;
            g.bb_h = bb.Height;

            // fonte sem MSAA
            ID3D11ShaderResourceView* src = g.mask.srv;
            if ( g.mask.count > 1 )
            {
                if ( !g.resolved.tex && !make_target( g.resolved, g.mask.w, g.mask.h, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 0, false, true ) ) return;
                c->ResolveSubresource( g.resolved.tex, 0, g.mask.tex, 0, DXGI_FORMAT_R8G8B8A8_UNORM );
                src = g.resolved.srv;
            }
            if ( !src ) return;

            const UINT fw = ( g.mask.w + 3 ) / 4, fh = ( g.mask.h + 3 ) / 4;
            for ( auto& f : g.field )
                if ( !f.tex && !make_target( f, fw, fh, DXGI_FORMAT_R16G16_FLOAT, 1, 0, true, true ) ) return;
            const UINT tw = ( g.mask.w + 1 ) / 2, th = ( g.mask.h + 1 ) / 2;
            for ( auto& t : g.trail )
                if ( !t.tex )
                {
                    if ( !make_target( t, tw, th, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 0, true, true ) ) return;
                    g.trail_frame = 0;   // rastro novo: sem historico
                }

            // HUD: copia pre-HUD do postfx_depth (pedida todo frame enquanto a aura liga)
            bool hud = false;
            ID3D11ShaderResourceView* hud_ref{};
            if ( depth::prepare( device, c, back_buffer ) && depth::has_hud_reference( ) )
                hud_ref = depth::hud_reference_srv( );
            if ( hud_ref )
            {
                if ( !g.present.tex || g.present.w != bb.Width || g.present.h != bb.Height )
                {
                    g.present.release( );
                    D3D11_TEXTURE2D_DESC td = bb;
                    td.Usage = D3D11_USAGE_DEFAULT;
                    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    td.CPUAccessFlags = 0;
                    td.MiscFlags = 0;
                    td.MipLevels = 1;
                    td.ArraySize = 1;
                    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
                    sd.Format = typed( bb.Format );
                    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    sd.Texture2D.MipLevels = 1;
                    if ( SUCCEEDED( device->CreateTexture2D( &td, nullptr, &g.present.tex ) ) && g.present.tex
                         && SUCCEEDED( device->CreateShaderResourceView( g.present.tex, &sd, &g.present.srv ) ) )
                    {
                        g.present.w = bb.Width;
                        g.present.h = bb.Height;
                    }
                    else
                        g.present.release( );
                }
                if ( g.present.tex && bb.SampleDesc.Count == 1 )
                {
                    c->CopyResource( g.present.tex, back_buffer );
                    hud = true;
                }
            }

            const auto& cfg = settings::g_esp.m_aura;
            const float size = std::clamp( cfg.size.value, 0.4f, 2.5f );
            const float px_per_texel = 4.0f * 1080.0f / std::max( g.mask_vp.Height, 1.0f );
            const float window = std::clamp( std::round( k_base_reach * size / px_per_texel ), 3.0f, static_cast< float >( k_max_window ) );

            constants k{};
            k.map[ 0 ] = g.mask_vp.Width / static_cast< float >( g.mask.w );
            k.map[ 1 ] = g.mask_vp.Height / static_cast< float >( g.mask.h );
            k.map[ 2 ] = g.mask_vp.TopLeftX / static_cast< float >( g.mask.w );
            k.map[ 3 ] = g.mask_vp.TopLeftY / static_cast< float >( g.mask.h );
            k.screen[ 0 ] = 1.0f / static_cast< float >( bb.Width );
            k.screen[ 1 ] = 1.0f / static_cast< float >( bb.Height );
            k.screen[ 2 ] = static_cast< float >( bb.Width );
            k.screen[ 3 ] = static_cast< float >( bb.Height );
            k.mask[ 0 ] = static_cast< float >( g.mask.w );
            k.mask[ 1 ] = static_cast< float >( g.mask.h );
            k.mask[ 2 ] = static_cast< float >( fw );
            k.mask[ 3 ] = static_cast< float >( fh );
            k.fmap[ 0 ] = static_cast< float >( g.mask.w ) / static_cast< float >( fw * 4 );
            k.fmap[ 1 ] = static_cast< float >( g.mask.h ) / static_cast< float >( fh * 4 );
            k.fmap[ 2 ] = px_per_texel;
            k.style[ 0 ] = static_cast< float >( std::clamp( cfg.style.value, 0, k_style_count - 1 ) );
            k.style[ 1 ] = g.anim_time;
            k.style[ 2 ] = window;
            k.style[ 3 ] = std::clamp( cfg.intensity.value, 0.0f, 2.0f );
            if ( cfg.custom_color.value )
            {
                const auto col = cfg.color.value.to_float( );
                k.color[ 0 ] = col[ 0 ];
                k.color[ 1 ] = col[ 1 ];
                k.color[ 2 ] = col[ 2 ];
                k.color[ 3 ] = 1.0f;
            }
            k.misc[ 0 ] = hud ? 1.0f : 0.0f;
            {
                const auto& f = k_flow[ static_cast< int >( k.style[ 0 ] ) ];
                const float speed = std::clamp( cfg.speed.value, 0.0f, 3.0f );
                k.trail[ 0 ] = std::clamp( g.frame_dt, 0.0f, 0.1f );
                k.trail[ 1 ] = f.life_d;
                k.trail[ 2 ] = f.life_e;
                k.trail[ 3 ] = g.trail_frame + 1 == g.frame ? 1.0f : 0.0f;   // pulou frame = recomeca
                k.flow[ 0 ] = f.rise * size * speed;
                k.flow[ 1 ] = f.turb * size * std::max( speed, 0.25f );
                k.flow[ 2 ] = static_cast< float >( tw );
                k.flow[ 3 ] = static_cast< float >( th );
            }

            present_state saved{};
            save_present( c, saved );
            c->IASetInputLayout( nullptr );
            c->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
            c->VSSetShader( g.vs, nullptr, 0 );
            c->GSSetShader( nullptr, nullptr, 0 );
            c->HSSetShader( nullptr, nullptr, 0 );
            c->DSSetShader( nullptr, nullptr, 0 );
            c->RSSetState( g.rs );
            c->OMSetDepthStencilState( nullptr, 0 );
            ID3D11SamplerState* samps[ 2 ]{ g.samp_lin, g.samp_pt };
            c->PSSetSamplers( 0, 2, samps );
            c->PSSetConstantBuffers( 0, 1, &g.cb );

            bool ok = write_constants( c, k );
            if ( ok )
            {
                pass( c, g.field[ 0 ].rtv, fw, fh, g.ps_down, &src, 1, nullptr );
                pass( c, g.field[ 1 ].rtv, fw, fh, g.ps_dist, &g.field[ 0 ].srv, 1, nullptr );
                k.fmap[ 3 ] = 1.0f;
                ok = write_constants( c, k );
            }
            if ( ok )
            {
                pass( c, g.field[ 0 ].rtv, fw, fh, g.ps_dist, &g.field[ 1 ].srv, 1, nullptr );
                // rastro: le o do frame anterior (t4), escreve no outro
                const int next = g.trail_cur ^ 1;
                ID3D11ShaderResourceView* tsrv[ 5 ]{ src, g.field[ 0 ].srv, nullptr, nullptr, g.trail[ g.trail_cur ].srv };
                pass( c, g.trail[ next ].rtv, tw, th, g.ps_trail, tsrv, 5, nullptr );
                g.trail_cur = next;
                g.trail_frame = g.frame;
                ID3D11ShaderResourceView* srvs[ 5 ]{ src, g.field[ 0 ].srv, hud ? g.present.srv : nullptr, hud ? hud_ref : nullptr, g.trail[ next ].srv };
                pass( c, rtv, bb.Width, bb.Height, g.ps_comp, srvs, 5, g.comp_blend );
                ++g.sec_compose;
                if ( !g.logged_compose )
                {
                    g.logged_compose = true;
                    diag::writef( diag::level::info, "[aura] first compose: mask %ux%u x%u vp %.0fx%.0f+%.0f,%.0f field %ux%u window %.0f, backbuffer %ux%u fmt %u, hud %s",
                                  g.mask.w, g.mask.h, g.mask.count, g.mask_vp.Width, g.mask_vp.Height, g.mask_vp.TopLeftX, g.mask_vp.TopLeftY,
                                  fw, fh, window, bb.Width, bb.Height, static_cast< unsigned >( bb.Format ), hud ? "protected" : "no reference" );
                }
            }
            restore_present( c, saved );
        }

    } // namespace

    target classify( std::uintptr_t owner_entity, std::uint32_t owner_hash )
    {
        const auto& cfg = settings::g_esp.m_aura;
        if ( k_retired || !cfg.enabled.value || !owner_entity ) return target::none;
        const bool players = cfg.enemies.value || cfg.team.value || cfg.local.value;
        // nenhum alvo marcado = so a arma ("gun aura")
        const bool gun = cfg.gun.value || ( !players && !cfg.arms.value );

        if ( owner_hash == "C_CS2HudModelWeapon"_hash ) return gun ? target::gun : target::none;
        if ( owner_hash == "C_CS2HudModelArms"_hash ) return cfg.arms.value ? target::arms : target::none;
        if ( owner_hash == "C_CS2HudModelAddon"_hash )
        {
            // luva pendura no arms; charm/sticker na arma — o primeiro ancestral decide
            std::uint32_t hash{};
            if ( !owning_ancestor( owner_entity, hash, 8 ) ) return target::none;
            if ( hash == "C_CS2HudModelArms"_hash ) return cfg.arms.value ? target::arms : target::none;
            if ( hash == "C_CS2HudModelWeapon"_hash ) return gun ? target::gun : target::none;
            return target::none;
        }
        if ( !players ) return target::none;

        auto pawn = owner_entity;
        if ( owner_hash != "C_CSPlayerPawn"_hash )
        {
            // arma/acessorio na mao do player (3a pessoa) segue o dono
            std::uint32_t hash{};
            pawn = owning_ancestor( owner_entity, hash, 4 );
            if ( !pawn || hash != "C_CSPlayerPawn"_hash ) return target::none;
        }
        if ( player_list::hidden_pawn( pawn ) ) return target::none;
        if ( memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 0 ) <= 0 ) return target::none;

        const auto local = systems::g_local.get( );
        if ( pawn == local.view_pawn( ) )
            return cfg.local.value && settings::g_misc.m_camera.external_view( ) ? target::local : target::none;
        const auto team = memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
        if ( local.is_this_other_team( team ) ) return cfg.enemies.value ? target::enemy : target::none;
        return cfg.team.value ? target::team : target::none;
    }

    void append_pass( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ),
                      std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view )
    {
        const auto material = systems::materials::find_aura( );
        if ( !material || !original_fn ) return;
        const auto before = detail::read_primitive_buffer( primitive_buffer );
        if ( !before ) return;
        const auto start = before->count( );
        original_fn( a1, scene_object, scene_view, primitive_buffer );
        const auto after = detail::read_primitive_buffer( primitive_buffer );
        if ( !after || after->count( ) <= start ) return;
        constexpr xdraw::color white{ 255, 255, 255, 255 };
        for ( auto i = start; i < after->count( ); ++i )
        {
            detail::replace_primitive( after->at( i ), material, white );
            detail::mark_primitive_last( after->at( i ) );
        }
    }

    void on_marker_bound( unsigned reg )
    {
        g.bound = true;
        g.reg = reg;
        g.owner_ps = nullptr;
        ++g.sec_binds;
    }

    void on_ps_resources( unsigned start, unsigned count )
    {
        if ( g.bound && g.reg >= start && g.reg < start + count )
            g.bound = false;
    }

    void on_before_draw( ID3D11DeviceContext* context )
    {
        if ( !g.bound || g.swapped || !context || context != g.immediate ) return;

        // Marcador continua ligado num draw de outro material (o registrador nao foi
        // reescrito): o PS muda => nao e' o nosso draw.
        ID3D11PixelShader* current{};
        context->PSGetShader( &current, nullptr, nullptr );
        const void* raw = current;
        safe_release( current );
        if ( !g.owner_ps ) g.owner_ps = raw;
        else if ( raw != g.owner_ps )
        {
            g.bound = false;
            return;
        }

        context->OMGetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, g.saved_rtv, &g.saved_dsv );
        context->PSGetShader( &g.saved_ps, nullptr, nullptr );
        context->OMGetBlendState( &g.saved_blend, g.saved_factor, &g.saved_sample_mask );
        g.swapped = true;

        auto* target = redirect_target( context );
        {
            depth::internal_scope internal{};
            context->OMSetRenderTargets( target ? 1 : 0, target ? &target : nullptr, g.saved_dsv );
        }
        // sem RT o draw nao escreve nada (material ja nao grava depth)
        context->PSSetShader( target ? mask_shader( context ) : g.ps_mask, nullptr, 0 );
        if ( target )
        {
            const FLOAT zero[ 4 ]{};
            context->OMSetBlendState( g.mask_blend, zero, 0xffffffffu );
            ++g.sec_redirect;
            if ( !g.logged_redirect )
            {
                g.logged_redirect = true;
                diag::writef( diag::level::info, "[aura] first redirect: mask %ux%u x%u, viewport %.0fx%.0f", g.mask.w, g.mask.h, g.mask.count,
                              g.mask_vp.Width, g.mask_vp.Height );
            }
        }
        else
            ++g.sec_suppress;
    }

    void on_after_draw( ID3D11DeviceContext* context )
    {
        if ( g.swapped && context == g.immediate ) restore_draw( context );
    }

    void apply_present( ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* back_buffer, ID3D11RenderTargetView* rtv )
    {
        if ( device && device != g.device )
        {
            shutdown( );
            g.device = device;
        }
        g.immediate = context;
        if ( g.swapped && context ) restore_draw( context );   // fim do draw perdido nunca atravessa o frame

        const auto now = std::chrono::steady_clock::now( );
        const auto& cfg = settings::g_esp.m_aura;
        g.want = !k_retired && cfg.enabled.value;
        if ( g.want )
        {
            const float dt = g.last_present.time_since_epoch( ).count( ) ? std::chrono::duration<float>( now - g.last_present ).count( ) : 0.0f;
            g.frame_dt = dt > 0.0f && dt < 0.25f ? dt : 0.0f;
            if ( dt > 0.0f && dt < 0.25f )
                g.anim_time = std::fmod( g.anim_time + dt * std::clamp( cfg.speed.value, 0.0f, 3.0f ), 3600.0f );
            depth::request( );   // copia pre-HUD (protege o HUD) + hooks de draw
            ensure_shaders( );
            if ( !g.failed && g.mask_frame == g.frame && g.mask.tex && back_buffer && rtv && context )
                compose( device, context, back_buffer, rtv );

            if ( now >= g.next_log )
            {
                if ( g.next_log.time_since_epoch( ).count( ) )
                    diag::writef( diag::level::info, "[aura] 10s: marker binds %u redirected %u suppressed %u composed %u", g.sec_binds, g.sec_redirect,
                                  g.sec_suppress, g.sec_compose );
                g.sec_binds = g.sec_redirect = g.sec_suppress = g.sec_compose = 0;
                g.next_log = now + std::chrono::seconds( 10 );
            }
        }
        else if ( g.mask.tex && g.mask_frame + 600 < g.frame )
            release_textures( );   // desligada ha ~10 s: devolve a VRAM
        g.last_present = now;

        // vira o frame: marcador do frame anterior nunca vale no proximo
        g.bound = false;
        g.owner_ps = nullptr;
        ++g.frame;
    }

    bool wants_draw_hooks( ) { return !k_retired && settings::g_esp.m_aura.enabled.value; }

    void on_resize( )
    {
        release_textures( );
        g.bb_w = g.bb_h = 0;
    }

    void shutdown( )
    {
        if ( g.swapped && g.immediate ) restore_draw( g.immediate );
        release_textures( );
        release_shaders( );
        g.device = nullptr;
        g.immediate = nullptr;
        g.bound = false;
    }

} // namespace features::esp::aura
