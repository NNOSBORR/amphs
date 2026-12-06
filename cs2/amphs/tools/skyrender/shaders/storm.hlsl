// Storm ! -- hamtarodeluxe, 2018-09-04.
// https://www.shadertoy.com/view/llycW1
// CC BY-NC-SA 3.0 https://creativecommons.org/licenses/by-nc-sa/3.0/
// fBm technique credited by original to Inigo Quilez, 2013 (same license).
// Adaptation 2026-09-05: HLSL, procedural volume noise replacing iChannel0,
// full-sphere Z-up sky, closed cloud motion/lightning, higher march quality.
// See storm.LICENSE.md. Intended for personal/non-commercial use.
#ifndef STORM_LOOP
#define STORM_LOOP iLoop
#endif
#ifndef STORM_STEPS
#define STORM_STEPS 56
#endif
// Amostras de sombra por luz. O bake usa 3; o shader sky ao vivo usa menos.
#ifndef STORM_SHADOW_TAPS
#define STORM_SHADOW_TAPS 3
#endif

float storm_hash(uint n)
{
    n = (n << 13u) ^ n;
    n = n * (n * n * 15731u + 789221u) + 1376312589u;
    return float(n & 0x7fffffffu) / 2147483647.0;
}
float storm_cell(int3 p)
{
    uint3 q = uint3(p) & 31u;
    return storm_hash(q.x + 32u*q.y + 1024u*q.z);
}
float storm_noise(float3 p)
{
    // Equivalent repeat-wrapped 32^3 random volume, quintic interpolation.
    float3 x = p*32.0;
    int3 cell = int3(floor(x));
    float3 f = frac(x);
    f = f*f*f*(f*(f*6.0-15.0)+10.0);
    float a = lerp(storm_cell(cell),storm_cell(cell+int3(1,0,0)),f.x);
    float b = lerp(storm_cell(cell+int3(0,1,0)),storm_cell(cell+int3(1,1,0)),f.x);
    float c = lerp(storm_cell(cell+int3(0,0,1)),storm_cell(cell+int3(1,0,1)),f.x);
    float d = lerp(storm_cell(cell+int3(0,1,1)),storm_cell(cell+int3(1,1,1)),f.x);
    return lerp(lerp(a,b,f.y),lerp(c,d,f.y),f.z);
}
float storm_noise1(float x)
{
    float v = floor(x), f=frac(x);
    return lerp(storm_hash(uint(int(v))),storm_hash(uint(int(v)+1)),f*f*(3.0-2.0*f));
}
float storm_fbm(float3 p)
{
    // HLSL rows contain the GLSL constructor's columns.
    const float3x3 m=float3x3(0,.8,.6,-.8,.36,-.48,-.6,-.48,.64);
    float v=.5*storm_noise(p); p=mul(p,m)*2.02;
    v+=.25*storm_noise(p); p=mul(p,m)*2.03;
    v+=.125*storm_noise(p); p=mul(p,m)*2.01;
    v+=.0625*storm_noise(p); p=mul(p,m)*2.04;
    return v+.03125*storm_noise(p);
}
float storm_density(float3 p,float phase)
{
    float falloff=saturate(1.0-length(p)/9.0);
    p*=.009;
    float3 drift=.025*float3(cos(phase),sin(phase),.55*sin(2.0*phase));
    float v=storm_fbm(p+drift*.22);
    v=storm_noise(p+drift+.15*v);
    return 1.3*saturate(v*falloff-.1);
}
float storm_transmission(float3 ro,float3 lightPos,float phase)
{
    float3 delta=lightPos-ro;
    float density=0;
    [unroll] for(int j=0;j<STORM_SHADOW_TAPS;++j)
        density+=storm_density(ro+delta*(float(j)/float(STORM_SHADOW_TAPS)),phase);
    return exp(-length(delta)*density/float(STORM_SHADOW_TAPS));
}
float3 storm_light(float3 p,float3 lightPos,float3 color,float strength,float phase)
{
    float distance=length(lightPos-p)+1.0;
    return color*(strength/(distance*distance))*storm_transmission(p,lightPos,phase);
}
float storm_pulse(float phase,float center,float width)
{
    return exp((cos(phase-center)-1.0)*width);
}
float3 storm_march(float3 rd,float phase)
{
    // Viewer inside the cloud volume: visible around the whole sphere.
    float3 ro=float3(.5,1.1,-.6);
    float stepLength=10.0/float(STORM_STEPS);
    float densitySum=0;
    float3 color=float3(.01,.02,.05);
    float flash=3.0*storm_pulse(phase,1.1,160.0)
        +1.6*storm_pulse(phase,1.34,290.0)
        +3.8*storm_pulse(phase,4.0,180.0)
        +1.4*storm_pulse(phase,4.25,240.0);
    float boltZ=3.5*sin(phase+.4);
    [loop] for(int i=0;i<STORM_STEPS;++i)
    {
        float t=(float(i)+.5)*stepLength;
        float3 p=ro+t*rd;
        float density=storm_density(p,phase);
        densitySum+=density;
        float3 lighting=storm_light(p,float3(-18,1.8,0),float3(.6,.25,.15),250,phase);
        lighting+=storm_light(p,float3(0,0,-15),float3(.1,.2,.6),200,phase);
        if(flash>.001)
        {
            float n=storm_noise1(.7*p.y)-.5-.2*p.y;
            lighting+=storm_light(p,float3(n,p.y,boltZ),float3(1,1,1),flash,phase);
        }
        color+=exp(-t*densitySum/float(i+1))*density
            *(float3(0,.025,.025)+lighting)*(30.0/float(STORM_STEPS));
    }
    return color;
}
void mainImage(out vec4 color,in vec2 fragCoord)
{
    float3 ray=skyDirFrag(fragCoord);
    float3 direction=float3(ray.x,ray.z,ray.y);
#ifdef STORM_PREVIEW
    direction=normalize(float3((2.0*fragCoord-iResolution.xy)/iResolution.y,-1.0));
#endif
    float3 displayColor=saturate(storm_march(direction,TAU*frac(STORM_LOOP)));
    // Original outputs display-referred values; exporter applies sRGB once.
    float3 linearColor;
    [unroll] for(int k=0;k<3;++k)
        linearColor[k]=displayColor[k]<=.04045 ? displayColor[k]/12.92
            : pow((displayColor[k]+.055)/1.055,2.4);
    color=vec4(linearColor,1);
}
