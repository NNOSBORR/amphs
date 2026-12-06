// Profundidade crua do motor -> distancia linear (unidades) numa R32_FLOAT do
// tamanho do backbuffer. Compilado duas vezes: sem e com DEPTH_MSAA. Com MSAA
// usa a amostra MAIS PERTO da camera (silhueta do viewmodel/corpo nunca vira
// "chao" na borda -> sem estilhacos de neve na mao). t1 = camada "foreground"
// (viewmodel desenhado depois de um clear proprio): onde ela tem geometria,
// sai z = 1 (perto).
#ifdef DEPTH_MSAA
Texture2DMS<float> depth_raw : register(t0);
Texture2DMS<float> depth_fg  : register(t1);
#else
Texture2D<float> depth_raw : register(t0);
Texture2D<float> depth_fg  : register(t1);
#endif

cbuffer ResolveCB : register(b0)
{
    float lin_a, lin_b, inv_l, clear_value;   // d = A + B/w; z = w * inv_l
    float src_w, src_h, has_fg, sky_value;
    float reversed, pad0, pad1, pad2;
};

bool is_clear(float d) { return !(abs(d - clear_value) > 1e-6); }

// Amostra mais perto entre as que tem geometria; tudo clear = clear.
float nearest_raw(int2 p)
{
#ifdef DEPTH_MSAA
    uint w, h, n;
    depth_raw.GetDimensions(w, h, n);
    float best = clear_value;
    bool any = false;
    [loop] for (uint s = 0; s < min(n, 16u); ++s)
    {
        float d = depth_raw.Load(p, s);
        if (is_clear(d)) continue;
        bool nearer = reversed > 0.5 ? d > best : d < best;
        if (!any || nearer) best = d;
        any = true;
    }
    return best;
#else
    return depth_raw.Load(int3(p, 0));
#endif
}

bool fg_hit(int2 p)
{
#ifdef DEPTH_MSAA
    uint w, h, n;
    depth_fg.GetDimensions(w, h, n);
    [loop] for (uint s = 0; s < min(n, 16u); ++s)
        if (!is_clear(depth_fg.Load(p, s))) return true;
    return false;
#else
    return !is_clear(depth_fg.Load(int3(p, 0)));
#endif
}

float main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    float2 size = float2(src_w, src_h);
    int2 p = int2(min(floor(uv * size), size - 1.0));
    if (has_fg > 0.5 && fg_hit(p)) return 1.0;
    float d = nearest_raw(p);
    // Igual ao clear (ou NaN) = nada desenhado = ceu.
    if (is_clear(d)) return sky_value;
    float z = lin_b / (d - lin_a) * inv_l;
    return (z > 0.0 && z < sky_value) ? z : sky_value;
}
