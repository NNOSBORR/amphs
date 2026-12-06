// Original periodic domain-warp study, inspired by the visual style of
// "Base warp fBM" by trinketMage: https://www.shadertoy.com/view/tdG3Rd
// No source or input texture from the reference is embedded.
// Flat UV material bake (not a panorama). Both UV axes and time are periodic.
float roseHash(float2 p)
{
    p = mod(p, 4.0);
    return fract(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}
float roseNoise(float2 p)
{
    float2 cell = floor(p), f = fract(p);
    f = f*f*f*(f*(f*6.0-15.0)+10.0);
    return mix(mix(roseHash(cell), roseHash(cell+float2(1,0)), f.x),
               mix(roseHash(cell+float2(0,1)), roseHash(cell+float2(1,1)), f.x), f.y);
}
float roseFbm(float2 p)
{
    float result = 0.0, amp = 0.5;
    [unroll] for(int k=0; k<3; ++k) {
        result += amp * roseNoise(p);
        p = p*2.0 + float2(3,5);
        amp *= 0.5;
    }
    return result / 0.875;
}
void mainImage(out float4 fragColor, in float2 fragCoord)
{
    float2 uv = fragCoord / iResolution.xy;
    float phase = TAU * iLoop;
    float2 orbit = float2(cos(phase),sin(phase));
    float2 p = uv * 4.0;
    float2 q = float2(roseFbm(p + orbit*0.55),
                      roseFbm(p + float2(2.8,1.3) - orbit*0.55));
    float2 r = float2(roseFbm(p + 2.0*q + float2(1.7,4.2) + orbit*0.45),
                      roseFbm(p + 2.0*q + float2(5.1,0.8) - orbit.yx*0.45));
    float field = roseFbm(p + 2.8*r);
    float t = saturate((field - 0.22)*1.85);
    float3 color = mix(float3(0.18,0.005,0.30), float3(0.76,0.0,0.52), smoothstep(0.1,0.48,t));
    color = mix(color,float3(1.0,0.015,0.60),smoothstep(0.4,0.68,t));
    color = mix(color,float3(1.0,0.65,0.94),smoothstep(0.68,0.94,t));
    // skyrender encodes linear -> sRGB on PNG export: decode the authored palette once.
    color = float3(color.r<=0.04045 ? color.r/12.92 : pow((color.r+0.055)/1.055,2.4),
                   color.g<=0.04045 ? color.g/12.92 : pow((color.g+0.055)/1.055,2.4),
                   color.b<=0.04045 ? color.b/12.92 : pow((color.b+0.055)/1.055,2.4));
    fragColor = float4(color,1.0);
}
