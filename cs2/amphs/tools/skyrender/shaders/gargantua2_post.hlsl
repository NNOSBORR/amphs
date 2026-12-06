// Gargantua 2 -- AIandDesign Image-pass adaptation, CC BY-NC-SA 3.0.
// https://www.shadertoy.com/view/NfVXDd ; see gargantua2.LICENSE.md.
// Spherical bloom instead of screen-space bloom: consistent at longitude seam
// and around poles. Linear HDR in, tone-mapped linear out; exporter adds sRGB.
Texture2D<float4> Scene : register(t0);
SamplerState SceneSampler : register(s0);

float2 sphere_uv(float3 d)
{
    return float2(atan2(d.y,d.x)/TAU+0.5,0.5-asin(clamp(d.z,-1.0,1.0))/PI);
}

float3 blur_level(float2 uv,float lod)
{
#ifdef GARGANTUA_PREVIEW
    float2 px=exp2(lod)/iResolution.xy;
    float3 color=Scene.SampleLevel(SceneSampler,uv,lod).rgb*4.0;
    [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x)
    {
        if(x==0 && y==0) continue;
        color+=Scene.SampleLevel(SceneSampler,uv+float2(x,y)*px,lod).rgb*((x==0 || y==0)?2.0:1.0);
    }
#else
    float3 d=skyDir(uv);
    float3 tangent=normalize(cross(abs(d.z)>0.99?float3(1,0,0):float3(0,0,1),d));
    float3 bitangent=cross(d,tangent);
    float spread=exp2(lod)*PI/iResolution.y;
    float3 color=Scene.SampleLevel(SceneSampler,uv,lod).rgb*4.0;
    [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x)
    {
        if(x==0 && y==0) continue;
        float3 ray=normalize(d+spread*(float(x)*tangent+float(y)*bitangent));
        color+=Scene.SampleLevel(SceneSampler,sphere_uv(ray),lod).rgb*((x==0 || y==0)?2.0:1.0);
    }
#endif
    return color/16.0;
}

void mainImage(out vec4 fragColor,in vec2 fragCoord)
{
    float2 uv=float2(fragCoord.x/iResolution.x,1.0-fragCoord.y/iResolution.y);
    float3 sharp=Scene.SampleLevel(SceneSampler,uv,0.0).rgb;
    // Match the reference's blur in ANGULAR units, not full panorama height.
    float scale=log2(max(iResolution.y/4705.0,0.125));
#ifdef GARGANTUA_PREVIEW
    scale=log2(max(iResolution.y/720.0,0.25));
#endif
    float3 nearBloom=blur_level(uv,max(1.0,1.8+scale));
    float3 midBloom=blur_level(uv,max(1.0,3.6+scale));
    float3 farBloom=blur_level(uv,max(1.0,5.4+scale));
    float3 haze=blur_level(uv,max(1.0,7.0+scale));
    float3 bloom=0.30*nearBloom+0.29*midBloom+0.25*farBloom+0.16*haze;
    float3 atmosphere=blur_level(uv,max(1.0,8.0+scale));
    float3 scatter=0.25*bloom;
    float veil=dot(atmosphere,float3(0.2126,0.7152,0.0722));
    scatter+=0.075*veil*float3(0.30,0.72,1.1);
    scatter+=0.04*(farBloom*0.6+haze*0.4)*float3(1.0,0.58,0.39);
    // Do not let the broad veiling turn the black silhouette into a grey
    // sphere. Attenuate only scattered light; foreground disc remains sharp.
    float centerAngle=acos(clamp(dot(skyDir(uv),float3(0,0.70710678118,0.70710678118)),-1.0,1.0));
#ifdef GARGANTUA_PREVIEW
    centerAngle=atan(length(2.0*(fragCoord-0.5*iResolution.xy)/iResolution.y)/2.8);
#endif
    float shadowScatter=smoothstep(0.095,0.17,centerAngle);
    float3 color=sharp+scatter*shadowScatter;
    color*=0.95;
    color=saturate((color*(2.51*color+0.03))/(color*(2.43*color+0.59)+0.14));
    fragColor=float4(color,1.0);
}
