// Gargantua 2 -- adaptation of AIandDesign's Buffer A, 2026-09-05.
// Source: https://www.shadertoy.com/view/NfVXDd
// CC BY-NC-SA 3.0 (Shadertoy default; see gargantua2.LICENSE.md).
// Changes: HLSL, fixed world-space panorama, closed-loop flow/twinkle,
// camera distance 16, no screen-space planets, HDR output for spherical bloom.

#ifndef GARGANTUA_LOOP
#define GARGANTUA_LOOP iLoop
#endif
#ifndef GARGANTUA_AA
#define GARGANTUA_AA 2
#endif
#define DISC_INNER 2.15
#define DISC_OUTER 14.5
#define DISC_POWER 5.8
#define MAX_STEPS 240

float phase_angle() { return TAU * frac( GARGANTUA_LOOP ); }

float hash31( float3 p )
{
    p = frac( p * 0.1031 ); p += dot( p, p.yzx + 33.33 );
    return frac( ( p.x + p.y ) * p.z );
}

float noise3( float3 p )
{
    float3 i = floor( p ), f = frac( p ); f = f*f*(3.0-2.0*f);
    return lerp(lerp(lerp(hash31(i),hash31(i+float3(1,0,0)),f.x),
                     lerp(hash31(i+float3(0,1,0)),hash31(i+float3(1,1,0)),f.x),f.y),
                lerp(lerp(hash31(i+float3(0,0,1)),hash31(i+float3(1,0,1)),f.x),
                     lerp(hash31(i+float3(0,1,1)),hash31(i+float3(1,1,1)),f.x),f.y),f.z);
}

float fbm( float3 p )
{
    float n=0.0, a=0.5;
    [unroll] for(int i=0;i<4;++i) { n+=a*noise3(p); p=p*2.03+float3(17.13,9.71,5.83); a*=0.5; }
    return n;
}

float4 disc( float3 p, float3 ray, float pixelSize )
{
    float r=length(p.xz);
    if(r<DISC_INNER || r>DISC_OUTER) return float4(0,0,0,0);
    float phase=phase_angle();
    // One whole revolution plus periodic differential shear: no discontinuous
    // ring speeds, unbounded noise translations, or end-of-loop crossfade.
    float orbital=pow(DISC_INNER/r,1.12);
    float phi=atan2(p.z,p.x)-phase-0.45*orbital*sin(phase);
    float spiral=phi+0.55*log(r);
    float3 flow=float3(cos(spiral)*4.5,sin(spiral)*4.5,r*1.7+p.y*12.0);
    float broad=fbm(flow+float3(0,0,0.18*sin(phase)));
    float curl=noise3(flow*1.9+float3(7.2,3.7,0.25*cos(phase)));
    float warpedR=r+0.40*(broad-0.5)+0.12*(curl-0.5);
    float bentPhi=phi+0.10*(broad-0.5);
    float wisps=fbm(float3(cos(bentPhi)*13.0,sin(bentPhi)*13.0,warpedR*24.0));
    float grain=noise3(float3(cos(phi)*31.0,sin(phi)*31.0,warpedR*45.0));
    float filtering=exp(-pow(pixelSize*45.0,2.0)*0.15);
    grain=lerp(0.5,grain,filtering);
    float filaments=pow(0.34+1.45*wisps,2.5)*(0.84+0.32*grain);
    float packets=noise3(float3(cos(phi)*3.5,sin(phi)*3.5,r*0.6));
    float clumps=pow(0.22+1.65*broad,3.0)*(0.38+1.30*smoothstep(0.24,0.76,packets));
    float inner=smoothstep(DISC_INNER,DISC_INNER+0.35,r);
    float outer=1.0-smoothstep(DISC_OUTER*0.50,DISC_OUTER,r);
    float heat=pow(DISC_INNER/r,2.1);
    float3 tangent=normalize(float3(-p.z,0,p.x));
    float doppler=clamp(1.0+0.20*dot(tangent,-normalize(ray)),0.7,1.3);
    float3 warm=lerp(float3(1.0,0.40,0.20),float3(1.0,0.78,0.65),pow(heat,0.35));
    warm=lerp(warm,float3(1.0,0.94,0.87),0.42*heat);
    float light=DISC_POWER*inner*outer*heat*filaments*clumps*doppler*doppler;
    return float4(warm*light,0.96*inner*outer);
}

float3 stars( float3 d, float pixelAngle )
{
    float3 ad=abs(d); float2 uv; float face;
    if(ad.x>ad.y && ad.x>ad.z) { uv=d.yz/ad.x; face=d.x>0?0.0:1.0; }
    else if(ad.y>ad.z) { uv=d.xz/ad.y; face=d.y>0?2.0:3.0; }
    else { uv=d.xy/ad.z; face=d.z>0?4.0:5.0; }
    float dust=fbm(d*4.0+float3(17,2,11));
    float3 col=float3(0.00014,0.00024,0.00028)*(0.25+1.2*dust);
    [unroll] for(int layer=0;layer<2;++layer)
    {
        float grid=layer==0?95.0:215.0;
        float2 g=uv*grid, cell=floor(g), f=frac(g);
        [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x)
        {
            float2 c=cell+float2(x,y);
            float h=hash31(float3(c,face+float(layer)*7.0));
            if(h>0.992)
            {
                float2 off=float2(hash31(float3(c,face+19.7)),hash31(float3(c,face+41.1)));
                float2 q=float2(x,y)+off-f;
                float width=max(0.055,pixelAngle*grid*0.45);
                float starPoint=exp(-dot(q,q)/(width*width));
                float power=3.6*(0.045+0.62*pow((h-0.992)/0.008,5.0));
                float3 tint=lerp(float3(0.58,0.73,1),float3(1,0.83,0.62),off.x);
                float twinkle=0.9+0.1*sin(phase_angle()+TAU*off.y);
                col+=tint*starPoint*power*twinkle;
            }
        }
    }
    return col;
}

float3 acceleration( float3 p, float h2 )
{
    float r2=max(dot(p,p),0.0001);
    return -1.5*h2*p/(r2*r2*sqrt(r2));
}

float3 lens_motion( float3 bent, float3 view, float3 axis )
{
    float radius=length(cross(view,axis));
    float influence=(1.0-smoothstep(0.15,0.65,radius))*smoothstep(0.0,0.5,dot(view,axis));
    float angle=0.018*influence*sin(phase_angle()-radius*12.0);
    return normalize(bent*cos(angle)+cross(axis,bent)*sin(angle)+axis*dot(axis,bent)*(1.0-cos(angle)));
}

float3 traceRay( float3 origin, float3 direction, float pixelAngle )
{
    float3 p=origin,v=direction,L=cross(p,v);
    float h2=dot(L,L); float3 a=acceleration(p,h2);
    float3 color=float3(0,0,0); float transmit=1.0; bool escaped=false;
    [loop] for(int step=0;step<MAX_STEPS;++step)
    {
        float r=length(p);
        if(r<1.015) break;
        if(r>32.0 && dot(p,v)>0.0) { escaped=true; break; }
        float dt=clamp(r*0.045,0.022,0.85);
        float3 next=p+v*dt+0.5*a*dt*dt;
        float3 nextA=acceleration(next,h2);
        float3 nextV=v+0.5*(a+nextA)*dt;
        if(min(p.y,next.y)<0.065 && max(p.y,next.y)>-0.065)
        {
            [loop] for(int layer=0;layer<3;++layer)
            {
                float height=(1.0-float(layer))*0.065*sign(p.y-next.y);
                if((p.y-height)*(next.y-height)<0.0)
                {
                    float t=(p.y-height)/(p.y-next.y);
                    float3 hit=lerp(p,next,t);
                    float4 emission=disc(hit,lerp(v,nextV,t),pixelAngle*length(hit-origin));
                    color+=transmit*emission.rgb*(layer==1?0.83:0.12);
                    transmit*=1.0-emission.a*(layer==1?0.94:0.12);
                }
            }
            if(transmit<0.015) break;
        }
        p=next; v=nextV; a=nextA;
    }
    if(escaped) color+=transmit*stars(lens_motion(normalize(v),direction,normalize(-origin)),pixelAngle);
    return color;
}

void mainImage( out vec4 fragColor, in vec2 fragCoord )
{
    // Reference inclination/roll, but fixed in world space at +45 degrees.
    float3 origin=16.0*float3(0,sin(0.075),cos(0.075));
    float3 forward=normalize(-origin);
    float3 right=normalize(cross(forward,float3(0,1,0)));
    float3 up=cross(right,forward);
    const float ce=0.70710678118, se=0.70710678118;
    float cr=cos(0.27),sr=sin(0.27);
    float3 color=float3(0,0,0);
    float pixelAngle=PI/iResolution.y;
    [loop] for(int y=0;y<GARGANTUA_AA;++y) [loop] for(int x=0;x<GARGANTUA_AA;++x)
    {
        float2 subpixel=(float2(x,y)+0.5)/float(GARGANTUA_AA)-0.5;
        float3 world=skyDirFrag(fragCoord+subpixel);
        float3 local=float3(world.x,ce*world.z-se*world.y,ce*world.y+se*world.z);
#ifdef GARGANTUA_PREVIEW
        local=normalize(float3(2.0*(fragCoord+subpixel-0.5*iResolution.xy)/iResolution.y,2.8));
        pixelAngle=2.0/(iResolution.y*2.8);
#endif
        float2 rolled=float2(cr*local.x+sr*local.y,-sr*local.x+cr*local.y);
        float3 ray=normalize(right*rolled.x+up*rolled.y+forward*local.z);
        color+=traceRay(origin,ray,pixelAngle/float(GARGANTUA_AA));
    }
    fragColor=float4(color/float(GARGANTUA_AA*GARGANTUA_AA),1);
}
