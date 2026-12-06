// Amostras cruas de profundidade numa grade pequena (calibracao do modelo de
// profundidade na CPU, postfx_depth.cpp). Cada texel da grade: x = centro,
// y = +step em x, z = +step em y. Amostra 0 no MSAA.
#ifdef DEPTH_MSAA
Texture2DMS<float> depth_raw : register(t0);
float load_raw(int2 p) { return depth_raw.Load(p, 0); }
#else
Texture2D<float> depth_raw : register(t0);
float load_raw(int2 p) { return depth_raw.Load(int3(p, 0)); }
#endif

cbuffer ProbeCB : register(b0)
{
    float src_w, src_h, step_px, pad0;
    float grid_w, grid_h, pad1, pad2;
};

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    float2 size = float2(src_w, src_h);
    float2 cell = floor(pos.xy);
    float2 p = (cell + 0.5) / float2(grid_w, grid_h) * size;
    int s = (int)step_px;
    int2 c = int2(clamp(floor(p), 0.0, size - 1.0 - step_px));
    return float4(load_raw(c), load_raw(c + int2(s, 0)), load_raw(c + int2(0, s)), 1.0);
}
