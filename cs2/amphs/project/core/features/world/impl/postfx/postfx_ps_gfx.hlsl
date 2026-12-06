// Graphics enhancer ("modo grafico" = qualidade de imagem) — passe final,
// full-res. Ordem: sharpen (CAS) > SSAO > clarity > bloom > vibrance > mix por
// strength. Cor/contraste/vinheta sao do postfx_ps_grade, nao daqui.
// t1 = meia resolucao do gfx_down + gfx_blur (rgb bloom, a luma local); so
// e' lido com blur_ready = 1 (preset sem bloom nem clarity pula a cadeia).
// t2 = AO meia-res (gfx_ao + gfx_ao_blur), t3 = cor crua do Present (mascara
// de HUD); so lidos com ssao > 0, que o C++ so liga com profundidade valida
// e postfx_depth::bind( ) feito (t4/t5/b1/s1).
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"
#include "postfx_gfx.hlsli"
Texture2D scene : register(t0);
Texture2D blurred : register(t1);
Texture2D ao_tex : register(t2);
Texture2D present_tex : register(t3);
SamplerState smp : register(s0);
cbuffer GfxCB : register(b0) {
    float sharpen; float clarity; float vibrance; float bloom;
    float strength; float blur_ready; float ssao; float hud_on;   // ssao = 0 sem profundidade
    float texel_x; float texel_y; float pad0; float pad1;
};

// Quanto o pixel e' HUD, SUAVE (0 mundo .. 1 HUD opaca) pela diferenca entre o
// Present e a copia pre-HUD. Nada de limiar duro (hud_mask): gradiente
// translucido do Panorama cruzando 1.5/255 ligava/desligava a AO numa linha
// fixa na tela, com o tom mudando junto com a AO ao mexer a camera (bug em
// jogo 10-07). HUD fraca (diferenca pequena) leva quase toda a AO do mundo
// de baixo; texto/icone opaco (diferenca grande) fica exato.
float hud_soft(float2 uv) {
    float3 d = abs(present_tex.SampleLevel(smp, uv, 0).rgb - g_depth_hud_ref.SampleLevel(g_depth_point, uv, 0).rgb);
    float m = smoothstep(1.5 / 255.0, 32.0 / 255.0, max(d.r, max(d.g, d.b)));
    return max(1.0 - depth_effect_fade(), m);
}

// Visibilidade (1 = sem oclusao). Upsample bilinear da meia-res; HUD nunca
// escurece — a profundidade e' de antes da HUD, entao o radar/texto em cima
// de uma quina pegaria a AO dela.
float ambient_occlusion(float2 uv) {
    // Ceu/viewmodel no full-res: o upsample bilinear vazaria AO da quina
    // vizinha pra borda deles.
    float z = linear_depth(uv);
    if (is_sky_depth(z)) return 1.0;
    float ao = lerp(1.0, ao_tex.SampleLevel(smp, uv, 0).r, ao_near_weight(z));
    if (hud_on > 0.5) ao = lerp(ao, 1.0, hud_soft(uv));
    return ao;
}

float3 sample_rgb(float2 uv) { return scene.Sample(smp, saturate(uv)).rgb; }

// CAS (AMD FidelityFX-style, cruz de 4 taps).
float3 cas(float2 uv, float3 c, float2 t, float amount) {
    float3 n = sample_rgb(uv - float2(0, t.y));
    float3 s = sample_rgb(uv + float2(0, t.y));
    float3 w = sample_rgb(uv - float2(t.x, 0));
    float3 e = sample_rgb(uv + float2(t.x, 0));
    float3 mn = min(c, min(min(n, s), min(w, e)));
    float3 mx = max(c, max(max(n, s), max(w, e)));
    float3 amp = sqrt(saturate(min(mn, 2.0 - mx) / max(mx, 1e-4)));
    float peak = -1.0 / lerp(8.0, 5.0, saturate(amount));
    float3 wgt = amp * peak;
    float3 r = (wgt * (n + s + w + e) + c) / (4.0 * wgt + 1.0);
    // Anti-ringing: no maximo 10% de overshoot da faixa local (borda dura
    // ceu/predio nao vira filete branco nem halo escuro).
    float3 lim = (mx - mn) * 0.1;
    return saturate(clamp(r, mn - lim, mx + lim));
}

// Puxa a cor pra dentro de [lo,hi] em direcao ao cinza de mesma luma, em vez
// de clipar por canal (clip por canal muda o matiz e estoura o ceu).
float3 gamut_fit(float3 c, float l, float lo, float hi) {
    l = clamp(l, lo, hi);
    float mx = max(c.r, max(c.g, c.b));
    float mn = min(c.r, min(c.g, c.b));
    float s = 1.0;
    if (mx > hi) s = min(s, (hi - l) / max(mx - l, 1e-5));
    if (mn < lo) s = min(s, (l - lo) / max(l - mn, 1e-5));
    return l + (c - l) * saturate(s);
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float4 base = scene.Sample(smp, uv);
    float3 c = base.rgb;
    float2 t = float2(texel_x, texel_y);

    if (sharpen > 0.0) c = cas(uv, c, t, sharpen);
    if (ssao > 0.0) c *= saturate(1.0 - (1.0 - ambient_occlusion(uv)) * ssao);

    if (blur_ready > 0.5) {
        float4 b = blurred.Sample(smp, uv);
        if (clarity > 0.0) {
            // Unsharp mask na luma, raio grande. Detalhe comprimido (halo
            // limitado em borda forte) e so nos meios-tons.
            float l = luma(c);
            float d = l - b.a;
            // Falloff gaussiano no tamanho do detalhe: realca textura/volume
            // (|d| ~0.02-0.1) e some em borda forte (|d| > 0.3), que e' onde
            // nasceria o halo classico de unsharp mask de raio grande.
            d *= exp(-d * d * 40.0);
            float mid = saturate(4.0 * l * (1.0 - l));
            c += d * clarity * 2.0 * mid;
        }
        if (bloom > 0.0) {
            // Screen blend: soma luz mas nunca passa de 1 (sem estourar o ceu).
            float3 g = b.rgb * bloom * 2.0;
            c = c + g * (1.0 - saturate(c));
        }
    }
    c = saturate(c);

    // Vibrance: satura mais o que esta pouco saturado (pele/ceu saturados
    // quase nao mexem). Teto/piso = o que a cor ja tinha (ou 0.97/0.03):
    // satura sem criar clip novo.
    if (vibrance > 0.0) {
        float l = luma(c);
        float cmx = max(c.r, max(c.g, c.b)), cmn = min(c.r, min(c.g, c.b));
        float sat = cmx - cmn;
        float amount = 1.0 + vibrance * (1.0 - sat) * (1.0 - sat);
        c = gamut_fit(lerp(l.xxx, c, amount), l, min(0.03, cmn), max(0.97, cmx));
    }
    return float4(lerp(base.rgb, saturate(c), saturate(strength)), base.a);
}
