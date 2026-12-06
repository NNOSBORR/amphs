// =============================================================================
// amphs skies: os ceus do antigo "animated skybox" (tools/skyrender) como pack
// do shader sky. GERADO por tools/skyshader/convert_skyrender.py - nao editar;
// editar o shader em tools/skyrender/shaders e rodar o conversor + embed.py.
// Creditos/licencas de cada ceu: tools/skyrender/shaders/*.LICENSE.md.
// =============================================================================

#define vec2 float2
#define vec3 float3
#define vec4 float4
#define ivec2 int2
#define ivec3 int3
#define ivec4 int4
#define bvec2 bool2
#define bvec3 bool3
#define mat2 float2x2
#define mat3 float3x3
#define mat4 float4x4
#define fract frac
#define mix lerp
#define mod(x,y) ((x)-(y)*floor((x)/(y)))
#define inversesqrt rsqrt
#define TAU 6.28318530718
#define PI  3.14159265359

// "Uniforms" do skyrender, preenchidos por SR_Begin a cada pixel.
static float  iTime       = 0.0;
static float  iLoop       = 0.0;
static float3 iResolution = float3(4096.0, 2048.0, 1.0);
static float  iFrameCount = 120.0;
static float  iFrame      = 0.0;
static float4 iMouse      = float4(0.0, 0.0, 0.0, 0.0);

// Mesma projecao do skyrender.cpp (u -> longitude, v -> latitude, Z-up).
float3 skyDir(float2 uv)
{
    float lon = (uv.x * 2.0 - 1.0) * PI;
    float lat = (0.5 - uv.y) * PI;
    float cl = cos(lat);
    return float3(cl * cos(lon), cl * sin(lon), sin(lat));
}

float3 skyDirFrag(float2 fragCoord)
{
    return skyDir(float2(fragCoord.x / iResolution.x, 1.0 - fragCoord.y / iResolution.y));
}

// Direcao -> fragCoord do bake (inversa exata do skyDirFrag).
float2 SR_Begin(float3 d, float time, float cycle)
{
    float c = max(cycle, 0.05);
    iTime = time;
    iLoop = frac(time / c);
    iFrame = floor(iLoop * iFrameCount);
    float res = clamp(Frame.y * 2.0, 1024.0, 4096.0);
    iResolution = float3(res * 2.0, res, 1.0);
    float u = atan2(d.y, d.x) / TAU + 0.5;
    float v = 0.5 - asin(clamp(d.z, -1.0, 1.0)) / PI;
    return float2(u * iResolution.x, (1.0 - v) * iResolution.y);
}

// Slider 0..1 com 0.5 = valor original.
float SR_Slider(int slot, float mn, float df, float mx)
{
    float s = saturate(Param(slot));
    return (s < 0.5) ? lerp(mn, df, s * 2.0) : lerp(df, mx, (s - 0.5) * 2.0);
}

// =============================================================================
// [0] Storm  (from storm.hlsl)
// =============================================================================
#define STO_STORM_STEPS 28
#define STO_STORM_SHADOW_TAPS 1
// Storm ! -- hamtarodeluxe, 2018-09-04.
// https://www.shadertoy.com/view/llycW1
// CC BY-NC-SA 3.0 https://creativecommons.org/licenses/by-nc-sa/3.0/
// fBm technique credited by original to Inigo Quilez, 2013 (same license).
// Adaptation 2026-09-05: HLSL, procedural volume noise replacing iChannel0,
// full-sphere Z-up sky, closed cloud motion/lightning, higher march quality.
// See storm.LICENSE.md. Intended for personal/non-commercial use.
#ifndef STO_STORM_LOOP
#define STO_STORM_LOOP iLoop
#endif
#ifndef STO_STORM_STEPS
#define STO_STORM_STEPS 56
#endif
// Amostras de sombra por luz. O bake usa 3; o shader sky ao vivo usa menos.
#ifndef STO_STORM_SHADOW_TAPS
#define STO_STORM_SHADOW_TAPS 3
#endif

float STO_storm_hash(uint n)
{
    n = (n << 13u) ^ n;
    n = n * (n * n * 15731u + 789221u) + 1376312589u;
    return float(n & 0x7fffffffu) / 2147483647.0;
}
float STO_storm_cell(int3 p)
{
    uint3 q = uint3(p) & 31u;
    return STO_storm_hash(q.x + 32u*q.y + 1024u*q.z);
}
float STO_storm_noise(float3 p)
{
    // Equivalent repeat-wrapped 32^3 random volume, quintic interpolation.
    float3 x = p*32.0;
    int3 cell = int3(floor(x));
    float3 f = frac(x);
    f = f*f*f*(f*(f*6.0-15.0)+10.0);
    float a = lerp(STO_storm_cell(cell),STO_storm_cell(cell+int3(1,0,0)),f.x);
    float b = lerp(STO_storm_cell(cell+int3(0,1,0)),STO_storm_cell(cell+int3(1,1,0)),f.x);
    float c = lerp(STO_storm_cell(cell+int3(0,0,1)),STO_storm_cell(cell+int3(1,0,1)),f.x);
    float d = lerp(STO_storm_cell(cell+int3(0,1,1)),STO_storm_cell(cell+int3(1,1,1)),f.x);
    return lerp(lerp(a,b,f.y),lerp(c,d,f.y),f.z);
}
float STO_storm_noise1(float x)
{
    float v = floor(x), f=frac(x);
    return lerp(STO_storm_hash(uint(int(v))),STO_storm_hash(uint(int(v)+1)),f*f*(3.0-2.0*f));
}
float STO_storm_fbm(float3 p)
{
    // HLSL rows contain the GLSL constructor's columns.
    const float3x3 m=float3x3(0,.8,.6,-.8,.36,-.48,-.6,-.48,.64);
    float v=.5*STO_storm_noise(p); p=mul(p,m)*2.02;
    v+=.25*STO_storm_noise(p); p=mul(p,m)*2.03;
    v+=.125*STO_storm_noise(p); p=mul(p,m)*2.01;
    v+=.0625*STO_storm_noise(p); p=mul(p,m)*2.04;
    return v+.03125*STO_storm_noise(p);
}
float STO_storm_density(float3 p,float phase)
{
    float falloff=saturate(1.0-length(p)/9.0);
    p*=.009;
    float3 drift=.025*float3(cos(phase),sin(phase),.55*sin(2.0*phase));
    float v=STO_storm_fbm(p+drift*.22);
    v=STO_storm_noise(p+drift+.15*v);
    return 1.3*saturate(v*falloff-.1);
}
float STO_storm_transmission(float3 ro,float3 lightPos,float phase)
{
    float3 delta=lightPos-ro;
    float density=0;
    [unroll] for(int j=0;j<STO_STORM_SHADOW_TAPS;++j)
        density+=STO_storm_density(ro+delta*(float(j)/float(STO_STORM_SHADOW_TAPS)),phase);
    return exp(-length(delta)*density/float(STO_STORM_SHADOW_TAPS));
}
float3 STO_storm_light(float3 p,float3 lightPos,float3 color,float strength,float phase)
{
    float distance=length(lightPos-p)+1.0;
    return color*(strength/(distance*distance))*STO_storm_transmission(p,lightPos,phase);
}
float STO_storm_pulse(float phase,float center,float width)
{
    return exp((cos(phase-center)-1.0)*width);
}
float3 STO_storm_march(float3 rd,float phase)
{
    // Viewer inside the cloud volume: visible around the whole sphere.
    float3 ro=float3(.5,1.1,-.6);
    float stepLength=10.0/float(STO_STORM_STEPS);
    float densitySum=0;
    float3 color=float3(.01,.02,.05);
    float flash=3.0*STO_storm_pulse(phase,1.1,160.0)
        +1.6*STO_storm_pulse(phase,1.34,290.0)
        +3.8*STO_storm_pulse(phase,4.0,180.0)
        +1.4*STO_storm_pulse(phase,4.25,240.0);
    float boltZ=3.5*sin(phase+.4);
    [loop] for(int i=0;i<STO_STORM_STEPS;++i)
    {
        float t=(float(i)+.5)*stepLength;
        float3 p=ro+t*rd;
        float density=STO_storm_density(p,phase);
        densitySum+=density;
        float3 lighting=STO_storm_light(p,float3(-18,1.8,0),float3(.6,.25,.15),250,phase);
        lighting+=STO_storm_light(p,float3(0,0,-15),float3(.1,.2,.6),200,phase);
        if(flash>.001)
        {
            float n=STO_storm_noise1(.7*p.y)-.5-.2*p.y;
            lighting+=STO_storm_light(p,float3(n,p.y,boltZ),float3(1,1,1),flash,phase);
        }
        color+=exp(-t*densitySum/float(i+1))*density
            *(float3(0,.025,.025)+lighting)*(30.0/float(STO_STORM_STEPS));
    }
    return color;
}
void STO_mainImage(out vec4 color,in vec2 fragCoord)
{
    float3 ray=skyDirFrag(fragCoord);
    float3 direction=float3(ray.x,ray.z,ray.y);
#ifdef STORM_PREVIEW
    direction=normalize(float3((2.0*fragCoord-iResolution.xy)/iResolution.y,-1.0));
#endif
    float3 displayColor=saturate(STO_storm_march(direction,TAU*frac(STO_STORM_LOOP)));
    // Original outputs display-referred values; exporter applies sRGB once.
    float3 linearColor;
    [unroll] for(int k=0;k<3;++k)
        linearColor[k]=displayColor[k]<=.04045 ? displayColor[k]/12.92
            : pow((displayColor[k]+.055)/1.055,2.4);
    color=vec4(linearColor,1);
}

float3 STO_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 8.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    STO_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [1] Aurora Borealis  (from boreal.hlsl)
// =============================================================================
// Boreal Starry Night -- adaptacao de "Boreal Starry Night" por BrutPitt
// (Michele Morrone), 2019-03-08. Original: https://www.shadertoy.com/view/3slXDB
// Fonte standalone: https://github.com/BrutPitt/BorealStarryNight
//
// Copyright (c) 2018-2024 Michele Morrone
// All rights reserved.
// https://michelemorrone.eu - https://brutpitt.com
//
// Distribuido sob os termos da licenca BSD 2-Clause. O aviso de copyright
// acima, a lista de condicoes e o disclaimer estao preservados em
// boreal.LICENSE.md, que acompanha este arquivo e os assets gerados.
//
// Ao contrario dos outros ceus do projeto, esta licenca é PERMISSIVA: nao tem
// clausula NC. Ver boreal.LICENSE.md.
//
// Mudancas (2026-09-09): GLSL -> HLSL; cena de tela virou ceu 360 Z-up; chao
// removido; aurora reancorada em coordenadas cilindricas periodicas em azimute;
// lua, cometa e campo de estrelas reconstruidos em espaco ANGULAR; animacao
// fechada em loop. Detalhes no LICENSE.md.

#ifndef BOR_BOREAL_LOOP
#define BOR_BOREAL_LOOP iLoop
#endif

// Ligas/desliga os elementos. O original mostra tudo (menos FRACTAL_SKY, que
// ja vem desligado la e nao foi portado -- ele usa fract(sin(iTime)) por
// quadro, que e ruido branco temporal e nao fecha loop de jeito nenhum).
#ifndef BOR_BOREAL_MOON
#define BOR_BOREAL_MOON 1
#endif
#ifndef BOR_BOREAL_COMET
#define BOR_BOREAL_COMET 1
#endif
#ifndef BOR_BOREAL_GLOW
#define BOR_BOREAL_GLOW 1
#endif

// Aurora: quantas celulas de ruido dao a volta no ceu, e quantas voltas
// INTEIRAS cada uma das 4 camadas faz por ciclo. O original anima empurrando
// o tempo no eixo z do ruido, o que nao fecha (o valor de ruido nao e
// periodico em z). Aqui cada camada gira um numero inteiro de voltas: cada
// uma sozinha e exatamente periodica, e como as taxas diferem a soma
// MORFA em vez de so deslizar. Mesma ideia das "whole rotations" do
// gargantua2, sem crossfade.
#ifndef BOR_BOREAL_WRAP
#define BOR_BOREAL_WRAP 1.05
#endif

// Centro da faixa da aurora, em fracao de 0 (horizonte) a 1 (zenite). Nao vem
// do original: la a vinheta era radial na TELA, e aqui a cortina precisa de um
// centro em elevacao. 0.52 = ~47 graus.
#ifndef BOR_BOREAL_BAND
#define BOR_BOREAL_BAND 0.52
#endif
#ifndef BOR_BOREAL_DRIFT_A
#define BOR_BOREAL_DRIFT_A 1.0
#endif
#ifndef BOR_BOREAL_DRIFT_B
#define BOR_BOREAL_DRIFT_B -2.0
#endif
#ifndef BOR_BOREAL_DRIFT_C
#define BOR_BOREAL_DRIFT_C 3.0
#endif
#ifndef BOR_BOREAL_DRIFT_D
#define BOR_BOREAL_DRIFT_D -1.0
#endif

// Lua: posicao e raio em GRAUS de ceu. A lua real tem 0.5 grau; a do original
// e estilizada e grande, entao o default aqui tambem e.
#ifndef BOR_BOREAL_MOON_AZIM
#define BOR_BOREAL_MOON_AZIM 31.0
#endif
#ifndef BOR_BOREAL_MOON_ELEV
#define BOR_BOREAL_MOON_ELEV 24.0
#endif
#ifndef BOR_BOREAL_MOON_RADIUS
#define BOR_BOREAL_MOON_RADIUS 3.8
#endif

// Cometa: passagens INTEIRAS por ciclo, e que fracao da passagem ele fica
// visivel. Inteiro = costura fechada.
#ifndef BOR_BOREAL_COMET_PASSES
#define BOR_BOREAL_COMET_PASSES 1.0
#endif
#ifndef BOR_BOREAL_COMET_DUTY
#define BOR_BOREAL_COMET_DUTY 0.42
#endif
// Larguras angulares em GRAUS. O original media em unidades de tela; aqui
// precisa ser angular e nao pode cair abaixo de ~2 texels, senao o rastro
// alia e vira pontilhado ao virar cubemap.
#ifndef BOR_BOREAL_COMET_BULB
#define BOR_BOREAL_COMET_BULB 0.7
#endif
#ifndef BOR_BOREAL_COMET_WIDTH
#define BOR_BOREAL_COMET_WIDTH 1.0
#endif

// Abaixo de que elevacao (graus) tudo apaga. O original multiplicava a cena
// por uma silhueta de terreno; num skybox isso seria chao pintado no ceu, com
// a geometria do mapa passando na frente. Trocado por apagamento no horizonte.
#ifndef BOR_BOREAL_HORIZON
#define BOR_BOREAL_HORIZON 16.0
#endif

// ---------------------------------------------------------------- utilidades
// (do original, sem mudanca)
float BOR_b_contrast( float v, float k ) { return clamp( k * ( v - 0.5 ) + 0.5, 0.0, 1.0 ); }
float3 BOR_b_gamma( float3 v, float g )   { return pow( max( v, 0.0 ), 1.0 / g ); }
float BOR_b_intensity( float3 c )         { return dot( c, float3( 0.299, 0.587, 0.114 ) ); }

float BOR_b_hash( float n ) { return frac( sin( n ) * 758.5453 ); }

// Ruido de valor em lattice inteiro, identico ao do original.
float BOR_b_noise( float3 x )
{
    float3 p = floor( x );
    float3 f = frac( x );
    float n = p.x + p.y * 57.0 + p.z * 800.0;
    return lerp( lerp( lerp( BOR_b_hash( n +   0.0 ), BOR_b_hash( n +   1.0 ), f.x ),
                       lerp( BOR_b_hash( n +  57.0 ), BOR_b_hash( n +  58.0 ), f.x ), f.y ),
                 lerp( lerp( BOR_b_hash( n + 800.0 ), BOR_b_hash( n + 801.0 ), f.x ),
                       lerp( BOR_b_hash( n + 857.0 ), BOR_b_hash( n + 858.0 ), f.x ), f.y ), f.z );
}

// 5 oitavas, com as escalas 2.02/2.03/2.01/2.04 do original -- os valores
// ligeiramente fora de 2.0 sao de proposito, evitam alinhamento de lattice.
float BOR_b_fbm( float3 p )
{
    float f  = 0.50000 * BOR_b_noise( p ); p *= 2.02;
          f += 0.25000 * BOR_b_noise( p ); p *= 2.03;
          f += 0.12500 * BOR_b_noise( p ); p *= 2.01;
          f += 0.06250 * BOR_b_noise( p ); p *= 2.04;
          f += 0.03125 * BOR_b_noise( p );
    return f * 1.032258;
}

// ------------------------------------------------------------------- aurora
float BOR_b_cloud( float3 p )
{
    p += BOR_b_fbm( float3( p.x, p.y, 0.0 ) * 0.5 ) * 2.25;
    float a = smoothstep( 0.0, 0.9, BOR_b_fbm( p * 2.0 ) * 2.2 - 1.1 );
    return a < 0.0 ? 0.0 : a;
}

// Coordenada da cortina. p.xy anda num CIRCULO, entao o campo e periodico em
// azimute por construcao -- sem isto a emenda de longitude do equiretangular
// corta a aurora ao meio. O raio cresce perto do horizonte, que e o que
// reproduz o leque do original (la vinha de dividir x pela altura de tela).
float3 BOR_b_curtain( float azimuth, float recession, float2 scale, float turns, float loop_phase )
{
    float a = azimuth + TAU * turns * frac( loop_phase );
#if BOREAL_SWAY
    // Gentle periodic sway for the Aurora Borealis preset, rather than full rotations.
    a = azimuth + 0.12 * sin(TAU * loop_phase + turns)
                + 0.04 * sin(2.0 * TAU * loop_phase - turns);
#endif
    float radius = recession * BOR_BOREAL_WRAP * scale.x;
    return float3( cos( a ) * radius, sin( a ) * radius, recession * scale.y );
}

// Vinheta do original (0.75 - dist*0.75), reancorada na elevacao: a cortina
// e mais forte na faixa media do ceu e cede no zenite.
float3 BOR_b_smooth_cloud( float3 c, float height )
{
    c *= 0.75 - saturate( abs( height - BOR_BOREAL_BAND ) * 1.35 ) * 0.75;
    float w = length( c );
    c = lerp( c * float3( 1.0, 1.2, 1.6 ), float3( w, w, w ) * float3( 1.0, 1.2, 1.0 ), w * 1.25 - 0.25 );
    return clamp( c, 0.0, 1.0 );
}

// SMOOTH_V do original: apaga quadraticamente abaixo do limiar. Os limiares
// .5/.35/.27 valem sem reescala, porque `height` aqui ocupa 0..1 do horizonte
// ao zenite igual ao position.y de tela do original.
float3 BOR_b_smooth_v( float3 c, float height, float threshold )
{
    if ( height < threshold )
    {
        float a = height / threshold;
        c *= a * a;
    }
    return c;
}

// --------------------------------------------------------------- star nest
// Volume "Star Nest" do original (speed 0, entao e estatico e fecha loop
// trivialmente). O raio de tela virou o raio do mundo: como e marcha
// volumetrica com dobra, funciona em 360 graus nativamente.
float3 BOR_b_starnest( float3 ray )
{
    const int   iterations = 16;
    const float formuparam = 0.53;
    const int   volsteps   = 4;
    const float stepsize   = 0.00733;
    const float tile       = 0.850;
    const float brightness = 0.0007;
    const float distfading = 1.75;

    float3 dir = ray;
    // As duas rotacoes do original, preservadas: orientam a estrutura da
    // dobra em relacao a direcao de vista.
    dir.xz = float2( dir.x * 0.803 + dir.z * 0.565, dir.x * 0.565 + dir.z * 0.803 );
    dir.xy = float2( dir.x * 0.9935 + dir.y * 0.0998, dir.x * 0.0998 + dir.y * 0.9935 );

    float3 from = float3( -0.4299, -0.7817, -0.3568 );

    float s = 0.0902, fade = 0.7, v = 0.0;
    [loop] for ( int r = 0; r < volsteps; ++r )
    {
        float3 p = from + s * dir * -9.9;
        p = abs( float3( tile, tile, tile ) - fmod( p, float3( tile * 2.0, tile * 2.0, tile * 2.0 ) ) );
        float pa = 0.0, a = 0.0;
        [loop] for ( int i = 0; i < iterations; ++i )
        {
            p = abs( p ) / dot( p, p ) - formuparam;
            a += abs( length( p ) - pa );
            pa = length( p );
        }
        a *= a * a;
        v += fade;
        v += s * a * brightness * fade;
        fade *= distfading;
        s += stepsize;
    }
    v = BOR_b_contrast( v * 0.009, 0.95 ) - 0.05;
    return BOR_b_gamma( float3( 0.43, 0.57, 0.97 ) * 1.7 * v, 0.7 );
}

// ------------------------------------------------------------- campo de estrelas
// O original usa nrand3(uv * iResolution.x): hash POR PIXEL, dependente da
// resolucao. Num panorama que vira cubemap isso viraria chuvisco e aliasing,
// e mudaria de aparencia a cada largura de render. Trocado por celulas
// ancoradas na face do cubo, como o gargantua2 -- estrela e um ponto no ceu,
// nao um pixel na textura.
float BOR_b_hash31( float3 p )
{
    p = frac( p * 0.1031 ); p += dot( p, p.yzx + 33.33 );
    return frac( ( p.x + p.y ) * p.z );
}

float3 BOR_b_starfield( float3 dir, float pixel_angle )
{
    float3 ad = abs( dir );
    float2 uv; float face;
    if ( ad.x > ad.y && ad.x > ad.z ) { uv = dir.yz / ad.x; face = dir.x > 0.0 ? 0.0 : 1.0; }
    else if ( ad.y > ad.z )           { uv = dir.xz / ad.y; face = dir.y > 0.0 ? 2.0 : 3.0; }
    else                              { uv = dir.xy / ad.z; face = dir.z > 0.0 ? 4.0 : 5.0; }

    float3 col = float3( 0.0, 0.0, 0.0 );
    [unroll] for ( int layer = 0; layer < 2; ++layer )
    {
        float grid = layer == 0 ? 110.0 : 240.0;
        float2 g = uv * grid, cell = floor( g ), f = frac( g );
        [unroll] for ( int y = -1; y <= 1; ++y )
        [unroll] for ( int x = -1; x <= 1; ++x )
        {
            float2 cc = cell + float2( x, y );
            float h = BOR_b_hash31( float3( cc, face + float( layer ) * 7.0 ) );
            if ( h > 0.9915 )
            {
                float2 off = float2( BOR_b_hash31( float3( cc, face + 19.7 ) ),
                                     BOR_b_hash31( float3( cc, face + 41.1 ) ) );
                float2 q = float2( x, y ) + off - f;
                // Largura minima amarrada ao tamanho do pixel: a estrela nunca
                // fica menor que um texel, que e o que causaria cintilacao
                // aleatoria ao virar cubemap.
                float width = max( 0.11, pixel_angle * grid * 0.55 );
                float spark = exp( -dot( q, q ) / ( width * width ) );
                float power = 0.9 * ( 0.05 + 0.75 * pow( ( h - 0.9915 ) / 0.0085, 5.0 ) );
                col += float3( 0.67, 0.83, 0.97 ) * spark * power;
            }
        }
    }
    return col;
}

// ------------------------------------------------------------------- cometa
// Distancia angular de `ray` ao arco de grande circulo A->B. O original media
// distancia a um segmento em espaco de tela; em ceu tem de ser geodesica,
// senao o rastro se deforma perto dos polos do equiretangular.
float BOR_b_arc_dist( float3 ray, float3 A, float3 B )
{
    float3 n = cross( A, B );
    float nl = length( n );
    if ( nl < 1e-6 ) return acos( clamp( dot( ray, A ), -1.0, 1.0 ) );
    n /= nl;

    float off = asin( clamp( dot( ray, n ), -1.0, 1.0 ) );
    float3 proj = normalize( ray - n * dot( ray, n ) );

    float total = acos( clamp( dot( A, B ), -1.0, 1.0 ) );
    float tA = acos( clamp( dot( proj, A ), -1.0, 1.0 ) );
    float tB = acos( clamp( dot( proj, B ), -1.0, 1.0 ) );

    float along = ( tA + tB > total + 1e-4 ) ? min( tA, tB ) : 0.0;
    return sqrt( off * off + along * along );
}

float3 BOR_b_dir( float azimuth_deg, float elevation_deg )
{
    float a = PI * azimuth_deg / 180.0, e = PI * elevation_deg / 180.0;
    return float3( cos( e ) * cos( a ), cos( e ) * sin( a ), sin( e ) );
}

float3 BOR_b_comet( float3 ray, float loop_phase )
{
    float s = frac( loop_phase * BOR_BOREAL_COMET_PASSES );
    if ( s > BOR_BOREAL_COMET_DUTY ) return float3( 0.0, 0.0, 0.0 );
    float t = s / BOR_BOREAL_COMET_DUTY;

    // Entra alto e cai, atravessando o azimute. Aparece e desaparece com
    // brilho suave nas duas pontas, senao a passagem "liga" de repente.
    float3 A = BOR_b_dir( -60.0, 62.0 );
    float3 B = BOR_b_dir(  70.0,  6.0 );
    float3 head = normalize( lerp( A, B, t ) );
    float3 tail = normalize( lerp( A, B, max( t - 0.085, 0.0 ) ) );

    float bright = smoothstep( 0.0, 0.16, t ) * ( 1.0 - smoothstep( 0.72, 1.0, t ) );
    if ( bright <= 0.0 ) return float3( 0.0, 0.0, 0.0 );

    float bulb_sigma = PI * BOR_BOREAL_COMET_BULB / 180.0;
    float trail_w    = PI * BOR_BOREAL_COMET_WIDTH / 180.0;

    float head_d = acos( clamp( dot( ray, head ), -1.0, 1.0 ) );
    float bulb = exp( -( head_d * head_d ) / ( bulb_sigma * bulb_sigma ) );

    float trail = BOR_b_arc_dist( ray, head, tail );
    float streak = smoothstep( trail_w, 0.0, trail );
    float inner  = smoothstep( trail_w * 0.4, 0.0, trail );

    float3 col = float3( 1.0, 0.92, 0.80 ) * bulb * 1.8
               + float3( 1.0, 0.70, 0.20 ) * streak * 0.42
               + float3( 1.0, 0.45, 0.08 ) * inner  * 0.46;
    return col * bright;
}

// --------------------------------------------------------------------- lua
void BOR_b_moon( float3 ray, out float3 disc, out float3 halo )
{
    float3 center = BOR_b_dir( BOR_BOREAL_MOON_AZIM, BOR_BOREAL_MOON_ELEV );
    float ang = acos( clamp( dot( ray, center ), -1.0, 1.0 ) );
    float radius = PI * BOR_BOREAL_MOON_RADIUS / 180.0;

    // Crescente: disco menos um disco deslocado, como no original. O
    // deslocamento e FRACAO do raio, senao mudar BOR_BOREAL_MOON_RADIUS muda a
    // fase da lua junto (com raio pequeno o disco de corte engolia tudo).
    float3 tangent = normalize( cross( center, float3( 0.0, 0.0, 1.0 ) ) );
    float3 tang_up = cross( tangent, center );
    float3 offset = normalize( center + ( tangent * 0.62 + tang_up * 0.35 ) * radius );
    float ang2 = acos( clamp( dot( ray, offset ), -1.0, 1.0 ) );

    float edge = radius * 0.06;
    float full  = 1.0 - smoothstep( radius - edge, radius + edge, ang );
    float carve = 1.0 - smoothstep( radius * 0.99 - edge, radius * 0.99 + edge, ang2 );

    disc = float3( 0.99, 0.7, 0.3 ) * clamp( full - carve, 0.0, 1.0 ) * 2.0;

    // Halo: os dois termos do original, agora em queda angular.
    float h1 = 1.0 - smoothstep( radius * 1.2, radius * 11.0, ang );
    float h2 = 1.0 - smoothstep( radius * 1.1, radius *  4.0, ang );
    halo = float3( 0.0, 0.2, 0.7 ) * 0.20 * h1
         + float3( 0.5, 0.5, 0.85 ) * 0.0725 * h2;
}

// ------------------------------------------------------------------- main
void BOR_mainImage( out vec4 color, in vec2 fragCoord )
{
    float3 ray = skyDirFrag( fragCoord );

    float elevation = asin( clamp( ray.z, -1.0, 1.0 ) );
    float azimuth   = atan2( ray.y, ray.x );
    // 0 no horizonte, 1 no zenite -- as MESMAS unidades do position.y de tela
    // do original, e por isso os limiares dele abaixo entram sem reescala.
    float height = saturate( elevation / ( PI * 0.5 ) );

    float loop_phase = frac( BOR_BOREAL_LOOP );
    // Tamanho angular do pixel, para o campo de estrelas nao aliasar.
    float pixel_angle = TAU / max( iResolution.x, 1.0 );

    // ------------------------------------------------------------- aurora
    float recession = 1.0 / ( height * 0.9 + 0.12 );

    float3 boreal =
          float3( 0.1, 1.0, 0.5  ) * BOR_b_cloud( BOR_b_curtain( azimuth, recession, float2( 1.2, 1.0 ), BOR_BOREAL_DRIFT_A, loop_phase ) ) * 0.9
        + float3( 0.1, 0.9, 0.7  ) * BOR_b_cloud( BOR_b_curtain( azimuth, recession, float2( 1.0, 0.7 ), BOR_BOREAL_DRIFT_B, loop_phase ) ) * 0.9
        + float3( 0.75, 0.3, 0.99) * BOR_b_cloud( BOR_b_curtain( azimuth, recession, float2( 0.8, 0.6 ), BOR_BOREAL_DRIFT_C, loop_phase ) ) * 0.5
        + float3( 0.0, 0.99, 0.99) * BOR_b_cloud( BOR_b_curtain( azimuth, recession, float2( 0.9, 0.5 ), BOR_BOREAL_DRIFT_D, loop_phase ) ) * 0.57;

    boreal = BOR_b_smooth_v( boreal, height, 0.5  );
    boreal = BOR_b_smooth_v( boreal, height, 0.35 );
    boreal = BOR_b_smooth_v( boreal, height, 0.27 );
    boreal = BOR_b_smooth_cloud( boreal, height );
    boreal = BOR_b_gamma( boreal, 1.3 );

    // ------------------------------------------------------------ estrelas
    float3 stars = BOR_b_starnest( ray ) + BOR_b_starfield( ray, pixel_angle );
    stars = BOR_b_smooth_v( stars, height, 0.37 );

    // ----------------------------------------------------------------- lua
    float3 moon = float3( 0.0, 0.0, 0.0 ), halo = float3( 0.0, 0.0, 0.0 );
#if BOR_BOREAL_MOON
    BOR_b_moon( ray, moon, halo );
#endif

    // -------------------------------------------------- brilho de horizonte
    float3 glow = float3( 0.0, 0.0, 0.0 );
#if BOR_BOREAL_GLOW
    float pos = 1.0 - height;
    glow = float3( 0.6, 0.3, 0.99 ) * ( pos >  0.45  ? ( pos - 0.45  ) * 0.65 : 0.0 )
         + float3( 0.0, 0.7, 0.99 ) * ( pos >= 0.585 ? ( pos - 0.585 ) * 0.60 : 0.0 )
         + float3( 0.5, 0.99, 0.99) * ( pos >= 0.67  ? ( pos - 0.67  ) * 0.99 : 0.0 );
#endif

    float3 comet = float3( 0.0, 0.0, 0.0 );
#if BOR_BOREAL_COMET
    comet = BOR_b_comet( ray, loop_phase );
#endif

    // ------------------------------------- atenuacoes cruzadas do original
    float ib = clamp( 1.0 - BOR_b_intensity( boreal ) * 3.0, 0.0, 1.0 ); ib *= ib;
    float im = 1.0 - BOR_b_intensity( moon );
    float ih = 1.0 - BOR_b_intensity( halo ) * 8.0;
    float is = 1.0 - BOR_b_intensity( glow ) * 6.0;

    float3 sky = ( ( moon + halo ) * ib * ib ) * is * is
               + glow
               + comet
               + stars * ib * ib * im * im * ih * ih * is * is;

    float3 display = boreal + sky;

    // O `* ground` do original virou apagamento no horizonte: o skybox nao
    // pinta terreno, a geometria do mapa e que ocupa essa parte.
    // Faixa simetrica em torno do horizonte. Com 1.5 grau isto virava uma
    // linha preta cortando o brilho de horizonte no meio do gradiente.
    float horizon_band = PI * BOR_BOREAL_HORIZON / 180.0;
    float horizon = smoothstep( -horizon_band, horizon_band, elevation );
    display = saturate( display ) * horizon;

    // Saida do ShaderToy e display-referred; o skyrender codifica linear ->
    // sRGB no PNG. Sem desfazer, a gamma entra duas vezes.
    float3 linear_color;
    [unroll] for ( int channel = 0; channel < 3; ++channel )
        linear_color[channel] = display[channel] <= 0.04045
            ? display[channel] / 12.92
            : pow( ( display[channel] + 0.055 ) / 1.055, 2.4 );

    color = vec4( max( linear_color, 0.0 ), 1.0 );
}

float3 BOR_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 6.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    BOR_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [2] Gargantua  (from gargantua2.hlsl)
// =============================================================================
#define GAR_GARGANTUA_AA 1
// Gargantua 2 -- adaptation of AIandDesign's Buffer A, 2026-09-05.
// Source: https://www.shadertoy.com/view/NfVXDd
// CC BY-NC-SA 3.0 (Shadertoy default; see gargantua2.LICENSE.md).
// Changes: HLSL, fixed world-space panorama, closed-loop flow/twinkle,
// camera distance 16, no screen-space planets, HDR output for spherical bloom.

#ifndef GAR_GARGANTUA_LOOP
#define GAR_GARGANTUA_LOOP iLoop
#endif
#ifndef GAR_GARGANTUA_AA
#define GAR_GARGANTUA_AA 2
#endif
#define GAR_DISC_INNER 2.15
#define GAR_DISC_OUTER 14.5
#define GAR_DISC_POWER 5.8
#define GAR_MAX_STEPS 240

float GAR_phase_angle() { return TAU * frac( GAR_GARGANTUA_LOOP ); }

float GAR_hash31( float3 p )
{
    p = frac( p * 0.1031 ); p += dot( p, p.yzx + 33.33 );
    return frac( ( p.x + p.y ) * p.z );
}

float GAR_noise3( float3 p )
{
    float3 i = floor( p ), f = frac( p ); f = f*f*(3.0-2.0*f);
    return lerp(lerp(lerp(GAR_hash31(i),GAR_hash31(i+float3(1,0,0)),f.x),
                     lerp(GAR_hash31(i+float3(0,1,0)),GAR_hash31(i+float3(1,1,0)),f.x),f.y),
                lerp(lerp(GAR_hash31(i+float3(0,0,1)),GAR_hash31(i+float3(1,0,1)),f.x),
                     lerp(GAR_hash31(i+float3(0,1,1)),GAR_hash31(i+float3(1,1,1)),f.x),f.y),f.z);
}

float GAR_fbm( float3 p )
{
    float n=0.0, a=0.5;
    [unroll] for(int i=0;i<4;++i) { n+=a*GAR_noise3(p); p=p*2.03+float3(17.13,9.71,5.83); a*=0.5; }
    return n;
}

float4 GAR_disc( float3 p, float3 ray, float pixelSize )
{
    float r=length(p.xz);
    if(r<GAR_DISC_INNER || r>GAR_DISC_OUTER) return float4(0,0,0,0);
    float phase=GAR_phase_angle();
    // One whole revolution plus periodic differential shear: no discontinuous
    // ring speeds, unbounded noise translations, or end-of-loop crossfade.
    float orbital=pow(GAR_DISC_INNER/r,1.12);
    float phi=atan2(p.z,p.x)-phase-0.45*orbital*sin(phase);
    float spiral=phi+0.55*log(r);
    float3 flow=float3(cos(spiral)*4.5,sin(spiral)*4.5,r*1.7+p.y*12.0);
    float broad=GAR_fbm(flow+float3(0,0,0.18*sin(phase)));
    float curl=GAR_noise3(flow*1.9+float3(7.2,3.7,0.25*cos(phase)));
    float warpedR=r+0.40*(broad-0.5)+0.12*(curl-0.5);
    float bentPhi=phi+0.10*(broad-0.5);
    float wisps=GAR_fbm(float3(cos(bentPhi)*13.0,sin(bentPhi)*13.0,warpedR*24.0));
    float grain=GAR_noise3(float3(cos(phi)*31.0,sin(phi)*31.0,warpedR*45.0));
    float filtering=exp(-pow(pixelSize*45.0,2.0)*0.15);
    grain=lerp(0.5,grain,filtering);
    float filaments=pow(0.34+1.45*wisps,2.5)*(0.84+0.32*grain);
    float packets=GAR_noise3(float3(cos(phi)*3.5,sin(phi)*3.5,r*0.6));
    float clumps=pow(0.22+1.65*broad,3.0)*(0.38+1.30*smoothstep(0.24,0.76,packets));
    float inner=smoothstep(GAR_DISC_INNER,GAR_DISC_INNER+0.35,r);
    float outer=1.0-smoothstep(GAR_DISC_OUTER*0.50,GAR_DISC_OUTER,r);
    float heat=pow(GAR_DISC_INNER/r,2.1);
    float3 tangent=normalize(float3(-p.z,0,p.x));
    float doppler=clamp(1.0+0.20*dot(tangent,-normalize(ray)),0.7,1.3);
    float3 warm=lerp(float3(1.0,0.40,0.20),float3(1.0,0.78,0.65),pow(heat,0.35));
    warm=lerp(warm,float3(1.0,0.94,0.87),0.42*heat);
    float light=GAR_DISC_POWER*inner*outer*heat*filaments*clumps*doppler*doppler;
    return float4(warm*light,0.96*inner*outer);
}

float3 GAR_stars( float3 d, float pixelAngle )
{
    float3 ad=abs(d); float2 uv; float face;
    if(ad.x>ad.y && ad.x>ad.z) { uv=d.yz/ad.x; face=d.x>0?0.0:1.0; }
    else if(ad.y>ad.z) { uv=d.xz/ad.y; face=d.y>0?2.0:3.0; }
    else { uv=d.xy/ad.z; face=d.z>0?4.0:5.0; }
    float dust=GAR_fbm(d*4.0+float3(17,2,11));
    float3 col=float3(0.00014,0.00024,0.00028)*(0.25+1.2*dust);
    [unroll] for(int layer=0;layer<2;++layer)
    {
        float grid=layer==0?95.0:215.0;
        float2 g=uv*grid, cell=floor(g), f=frac(g);
        [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x)
        {
            float2 c=cell+float2(x,y);
            float h=GAR_hash31(float3(c,face+float(layer)*7.0));
            if(h>0.992)
            {
                float2 off=float2(GAR_hash31(float3(c,face+19.7)),GAR_hash31(float3(c,face+41.1)));
                float2 q=float2(x,y)+off-f;
                float width=max(0.055,pixelAngle*grid*0.45);
                float starPoint=exp(-dot(q,q)/(width*width));
                float power=3.6*(0.045+0.62*pow((h-0.992)/0.008,5.0));
                float3 tint=lerp(float3(0.58,0.73,1),float3(1,0.83,0.62),off.x);
                float twinkle=0.9+0.1*sin(GAR_phase_angle()+TAU*off.y);
                col+=tint*starPoint*power*twinkle;
            }
        }
    }
    return col;
}

float3 GAR_acceleration( float3 p, float h2 )
{
    float r2=max(dot(p,p),0.0001);
    return -1.5*h2*p/(r2*r2*sqrt(r2));
}

float3 GAR_lens_motion( float3 bent, float3 view, float3 axis )
{
    float radius=length(cross(view,axis));
    float influence=(1.0-smoothstep(0.15,0.65,radius))*smoothstep(0.0,0.5,dot(view,axis));
    float angle=0.018*influence*sin(GAR_phase_angle()-radius*12.0);
    return normalize(bent*cos(angle)+cross(axis,bent)*sin(angle)+axis*dot(axis,bent)*(1.0-cos(angle)));
}

float3 GAR_traceRay( float3 origin, float3 direction, float pixelAngle )
{
    float3 p=origin,v=direction,L=cross(p,v);
    float h2=dot(L,L); float3 a=GAR_acceleration(p,h2);
    float3 color=float3(0,0,0); float transmit=1.0; bool escaped=false;
    [loop] for(int step=0;step<GAR_MAX_STEPS;++step)
    {
        float r=length(p);
        if(r<1.015) break;
        if(r>32.0 && dot(p,v)>0.0) { escaped=true; break; }
        float dt=clamp(r*0.045,0.022,0.85);
        float3 next=p+v*dt+0.5*a*dt*dt;
        float3 nextA=GAR_acceleration(next,h2);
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
                    float4 emission=GAR_disc(hit,lerp(v,nextV,t),pixelAngle*length(hit-origin));
                    color+=transmit*emission.rgb*(layer==1?0.83:0.12);
                    transmit*=1.0-emission.a*(layer==1?0.94:0.12);
                }
            }
            if(transmit<0.015) break;
        }
        p=next; v=nextV; a=nextA;
    }
    if(escaped) color+=transmit*GAR_stars(GAR_lens_motion(normalize(v),direction,normalize(-origin)),pixelAngle);
    return color;
}

void GAR_mainImage( out vec4 fragColor, in vec2 fragCoord )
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
    [loop] for(int y=0;y<GAR_GARGANTUA_AA;++y) [loop] for(int x=0;x<GAR_GARGANTUA_AA;++x)
    {
        float2 subpixel=(float2(x,y)+0.5)/float(GAR_GARGANTUA_AA)-0.5;
        float3 world=skyDirFrag(fragCoord+subpixel);
        float3 local=float3(world.x,ce*world.z-se*world.y,ce*world.y+se*world.z);
#ifdef GARGANTUA_PREVIEW
        local=normalize(float3(2.0*(fragCoord+subpixel-0.5*iResolution.xy)/iResolution.y,2.8));
        pixelAngle=2.0/(iResolution.y*2.8);
#endif
        float2 rolled=float2(cr*local.x+sr*local.y,-sr*local.x+cr*local.y);
        float3 ray=normalize(right*rolled.x+up*rolled.y+forward*local.z);
        color+=GAR_traceRay(origin,ray,pixelAngle/float(GAR_GARGANTUA_AA));
    }
    fragColor=float4(color/float(GAR_GARGANTUA_AA*GAR_GARGANTUA_AA),1);
}

float3 GAR_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    GAR_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [3] Purple Vortex  (from purple_vortex.hlsl)
// =============================================================================
// Purple Vortex: user-approved purple variant of Abstract Vortex.
// Fixed +65-degree axis; unchanged approved luminance palette (2026-09-05).
// Abstract Vortex -- Frostbyte_ ("Shader by Frostbyte"), 2026-01-06.
// Original: https://www.shadertoy.com/view/wcyBD3
// Licensed under CC BY-NC-SA 4.0:
// https://creativecommons.org/licenses/by-nc-sa/4.0/
// Adaptation (2026-09-05), same license: GLSL -> HLSL, initialized state,
// 360-degree Z-up sky projection, elevated tunnel axis, periodic animation.
// Personal/non-commercial use confirmed by the user. See purple_vortex.LICENSE.md.
//
// Original credits: influenced by Xor's Surf 2 (3fKSzc); Xor's Dot Noise
// (wfsyRX); ACES tonemap (Xc3yzM). Original fork: Abstract Slime (tcKczz).
// All referenced shader IDs are at https://www.shadertoy.com/view/<id>.

#ifndef PVX_PURPLE_LOOP
#define PVX_PURPLE_LOOP iLoop
#endif

// GLSL mat2 constructors are column-major. Preserve the original rotation.
float2 PVX_vortex_rotate( float2 v, float angle )
{
    float s = sin( angle ), c = cos( angle );
    return float2( c * v.x + s * v.y, -s * v.x + c * v.y );
}

float3 PVX_vortex_aces( float3 color )
{
    // Rows here store the GLSL columns; mul(vector, matrix) is intentional.
    const float3x3 m1 = float3x3(
        0.59719, 0.07600, 0.02840,
        0.35458, 0.90834, 0.13383,
        0.04823, 0.01566, 0.83777 );
    const float3x3 m2 = float3x3(
        1.60475, -0.10208, -0.00327,
        -0.53108, 1.10813, -0.07276,
        -0.07367, -0.00605, 1.07602 );
    float3 v = mul( color, m1 );
    float3 a = v * ( v + 0.0245786 ) - 0.000090537;
    float3 b = v * ( 0.983729 * v + 0.4329510 ) + 0.238081;
    return saturate( mul( a / b, m2 ) );
}

// Xor's Dot Noise: https://www.shadertoy.com/view/wfsyRX
float PVX_vortex_noise( float3 p )
{
    const float PHI = 1.618033988;
    const float3x3 GOLD = float3x3(
        -0.571464913, +0.814921382, +0.096597072,
        -0.278044873, -0.303026659, +0.911518454,
        +0.772087367, +0.494042493, +0.399753815 );
    return dot( cos( mul( p, GOLD ) ), sin( mul( GOLD, PHI * p ) ) );
}

float3 PVX_vortex_volume( float3 direction, float loop_phase )
{
    // Original endless translation cannot close (dot noise has irrational
    // frequencies). Keep the volume and march, but use a closed camera path
    // and whole rotations, rather than crossfading two different tunnels.
    float phase = TAU * frac( loop_phase );
    float3 p = float3( 0.0, 0.0, 16.0 + 0.65 * sin( phase ) );
    float3 light = float3( 0.0, 0.0, 0.0 );
    [unroll] for ( int i = 0; i < 10; ++i )
    {
        float3 b = p;
        b.xy = PVX_vortex_rotate( sin( b.xy ), 24.0 + phase + b.z * 3.0 );
        float step_size = 0.001 + abs( PVX_vortex_noise( b * 12.0 ) / 12.0
                                     - PVX_vortex_noise( b ) ) * 0.4;
        step_size = max( step_size, 2.0 - length( p.xy ) );
        step_size += abs( p.y * 0.75 + sin( p.z + 1.6 + phase + p.x * 1.5 ) ) * 0.2;
        p += direction * step_size;
        light += ( 1.0 + sin( float( i ) + length( p.xy * 0.1 )
                              + float3( 3.0, 1.5, 1.0 ) ) ) / step_size;
    }
    return PVX_vortex_aces( light * light / 600.0 );
}

void PVX_mainImage( out vec4 color, in vec2 fragCoord )
{
    float3 world_ray = skyDirFrag( fragCoord );
    // Tunnel points 65 degrees ABOVE the horizon, with world Z up. Rays are
    // sampled over the full sphere, never a flat ShaderToy screenshot.
    const float elevation = PI * ( 65.0 / 180.0 );
    const float c = cos( elevation ), s = sin( elevation );
    float3 direction = float3( world_ray.x,
                              c * world_ray.z - s * world_ray.y,
                              c * world_ray.y + s * world_ray.z );
    float3 display_color = PVX_vortex_volume( direction, PVX_PURPLE_LOOP );
    float l=dot(display_color,float3(.2126,.7152,.0722));
    float3 purple=lerp(float3(.007,.002,.022),float3(.29,.025,.57),smoothstep(.02,.52,l));
    purple=lerp(purple,float3(.83,.42,1.0),smoothstep(.42,.94,l));
    display_color=purple;
    // ShaderToy's displayed output is already display-referred. skyrender
    // encodes linear -> sRGB for PNG, so undo that here to avoid lifting
    // shadows twice and washing out the approved purple contrast.
    float3 linear_color;
    [unroll] for ( int channel = 0; channel < 3; ++channel )
        linear_color[channel] = display_color[channel] <= 0.04045
            ? display_color[channel] / 12.92
            : pow( ( display_color[channel] + 0.055 ) / 1.055, 2.4 );
    color = vec4( linear_color, 1.0 );
}

float3 PVX_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    PVX_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [4] Abstract Vortex  (from abstract_vortex.hlsl)
// =============================================================================
// Abstract Vortex -- Frostbyte_ ("Shader by Frostbyte"), 2026-01-06.
// Original: https://www.shadertoy.com/view/wcyBD3
// Licensed under CC BY-NC-SA 4.0:
// https://creativecommons.org/licenses/by-nc-sa/4.0/
// Adaptation (2026-09-05), same license: GLSL -> HLSL, initialized state,
// 360-degree Z-up sky projection, elevated tunnel axis, periodic animation.
// Personal/non-commercial use confirmed by the user. See abstract_vortex.LICENSE.md.
//
// Original credits: influenced by Xor's Surf 2 (3fKSzc); Xor's Dot Noise
// (wfsyRX); ACES tonemap (Xc3yzM). Original fork: Abstract Slime (tcKczz).
// All referenced shader IDs are at https://www.shadertoy.com/view/<id>.

#ifndef AVX_ABSTRACT_LOOP
#define AVX_ABSTRACT_LOOP iLoop
#endif

// GLSL mat2 constructors are column-major. Preserve the original rotation.
float2 AVX_vortex_rotate( float2 v, float angle )
{
    float s = sin( angle ), c = cos( angle );
    return float2( c * v.x + s * v.y, -s * v.x + c * v.y );
}

float3 AVX_vortex_aces( float3 color )
{
    // Rows here store the GLSL columns; mul(vector, matrix) is intentional.
    const float3x3 m1 = float3x3(
        0.59719, 0.07600, 0.02840,
        0.35458, 0.90834, 0.13383,
        0.04823, 0.01566, 0.83777 );
    const float3x3 m2 = float3x3(
        1.60475, -0.10208, -0.00327,
        -0.53108, 1.10813, -0.07276,
        -0.07367, -0.00605, 1.07602 );
    float3 v = mul( color, m1 );
    float3 a = v * ( v + 0.0245786 ) - 0.000090537;
    float3 b = v * ( 0.983729 * v + 0.4329510 ) + 0.238081;
    return saturate( mul( a / b, m2 ) );
}

// Xor's Dot Noise: https://www.shadertoy.com/view/wfsyRX
float AVX_vortex_noise( float3 p )
{
    const float PHI = 1.618033988;
    const float3x3 GOLD = float3x3(
        -0.571464913, +0.814921382, +0.096597072,
        -0.278044873, -0.303026659, +0.911518454,
        +0.772087367, +0.494042493, +0.399753815 );
    return dot( cos( mul( p, GOLD ) ), sin( mul( GOLD, PHI * p ) ) );
}

float3 AVX_vortex_volume( float3 direction, float loop_phase )
{
    // Original endless translation cannot close (dot noise has irrational
    // frequencies). Keep the volume and march, but use a closed camera path
    // and whole rotations, rather than crossfading two different tunnels.
    float phase = TAU * frac( loop_phase );
    float3 p = float3( 0.0, 0.0, 16.0 + 0.65 * sin( phase ) );
    float3 light = float3( 0.0, 0.0, 0.0 );
    [unroll] for ( int i = 0; i < 10; ++i )
    {
        float3 b = p;
        b.xy = AVX_vortex_rotate( sin( b.xy ), 24.0 + phase + b.z * 3.0 );
        float step_size = 0.001 + abs( AVX_vortex_noise( b * 12.0 ) / 12.0
                                     - AVX_vortex_noise( b ) ) * 0.4;
        step_size = max( step_size, 2.0 - length( p.xy ) );
        step_size += abs( p.y * 0.75 + sin( p.z + 1.6 + phase + p.x * 1.5 ) ) * 0.2;
        p += direction * step_size;
        light += ( 1.0 + sin( float( i ) + length( p.xy * 0.1 )
                              + float3( 3.0, 1.5, 1.0 ) ) ) / step_size;
    }
    return AVX_vortex_aces( light * light / 600.0 );
}

void AVX_mainImage( out vec4 color, in vec2 fragCoord )
{
    float3 world_ray = skyDirFrag( fragCoord );
    // Tunnel points 55 degrees ABOVE the horizon, with world Z up. Rays are
    // sampled over the full sphere, never a flat ShaderToy screenshot.
    const float elevation = PI * ( 55.0 / 180.0 );
    const float c = cos( elevation ), s = sin( elevation );
    float3 direction = float3( world_ray.x,
                              c * world_ray.z - s * world_ray.y,
                              c * world_ray.y + s * world_ray.z );
#ifdef ABSTRACT_PREVIEW
    direction = normalize( float3( ( 2.0 * fragCoord - iResolution.xy ) / iResolution.y, 1.0 ) );
#endif
    float3 display_color = AVX_vortex_volume( direction, AVX_ABSTRACT_LOOP );
    // ShaderToy's displayed output is already display-referred. skyrender
    // encodes linear -> sRGB for PNG, so undo that here to avoid lifting
    // shadows twice and washing out the original blue/copper contrast.
    float3 linear_color;
    [unroll] for ( int channel = 0; channel < 3; ++channel )
        linear_color[channel] = display_color[channel] <= 0.04045
            ? display_color[channel] / 12.92
            : pow( ( display_color[channel] + 0.055 ) / 1.055, 2.4 );
    color = vec4( linear_color, 1.0 );
}

float3 AVX_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    AVX_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [5] Sharingan  (from sharingan.hlsl)
// =============================================================================
// Sharingan sky, 2026-09-05. Personal/non-commercial adaptation.
// Mangekyo/tomoe construction adapted from sharingan_Itachi by Learner_CC
// (CC, 2020): https://www.shadertoy.com/view/3ddfWX -- CC BY-NC-SA 3.0.
// Additional visual references: https://www.shadertoy.com/view/NXjGWV
// and https://www.youtube.com/shorts/WgBlu6KwzjA (not sampled/copied media).
// New sky projection, eyelids, veins, blood animation and shading.
// See sharingan.LICENSE.md for attribution and modification details.
#ifndef SHA_SHARINGAN_LOOP
#define SHA_SHARINGAN_LOOP iLoop
#endif

float2 SHA_eyeRotate(float2 p,float a)
{
    float c=cos(a),s=sin(a);
    return float2(c*p.x+s*p.y,-s*p.x+c*p.y);
}
float SHA_itachiCircle(float2 p,float r)
{
    return 1.0-smoothstep(.9*r,r,length(p)-r);
}
float SHA_itachiSemi(float2 p,float r)
{
    return SHA_itachiCircle(p,r)*step(0.0,p.y);
}
float SHA_itachiTomoe(float2 p,float progress)
{
    float v=SHA_itachiCircle(p,.2-.1*progress);
    v+=SHA_itachiSemi(p+float2(-.2-.2*progress,0),.3);
    v-=SHA_itachiSemi(p+float2(-.6,0),.15+.05*progress);
    return step(1.0,v);
}
float SHA_itachiPattern(float2 p,float progress)
{
    float value=SHA_itachiCircle(p,.5);
    float2 q=(3.0-2.0*progress)*p;
    float2 offset=-(1.5-1.4*progress)*float2(cos(PI/3.0),sin(PI/3.0));
    value-=SHA_itachiTomoe(SHA_eyeRotate(q,PI)+offset,progress);
    value-=SHA_itachiTomoe(SHA_eyeRotate(q,5.0*PI/3.0)+offset,progress);
    value-=SHA_itachiTomoe(SHA_eyeRotate(q,-5.0*PI/3.0)+offset,progress);
    value-=(1.0-4.0*progress)*SHA_itachiCircle(p,.06);
    value-=(SHA_itachiCircle(p,.28)-SHA_itachiCircle(p,.25))*(1.0-progress);
    value-=SHA_itachiCircle(p,.48)-SHA_itachiCircle(p,.45);
    return saturate(value);
}
float SHA_eyeSegment(float2 p,float2 a,float2 b)
{
    float2 d=b-a;
    return length(p-a-d*saturate(dot(p-a,d)/max(dot(d,d),.00001)));
}
float SHA_eyeVeins(float2 p,float aa)
{
    float veins=0;
    [unroll] for(int side=-1;side<=1;side+=2)
    {
        float2 q=float2(p.x*float(side),p.y);
        [loop] for(int j=0;j<6;++j)
        {
            float id=float(j);
            float2 start=float2(.77,-.19+id*.071);
            float2 end=float2(.30+.04*cos(id*3.0),-.26+id*.105);
            float distance=1;
            float2 previous=start;
            [unroll] for(int k=1;k<=5;++k)
            {
                float f=float(k)/5.0;
                float2 next=lerp(start,end,f);
                next+=float2(.014*sin(id*7.0+float(k)*3.1),.018*sin(id*3.0+float(k)*2.7))*sin(PI*f);
                distance=min(distance,SHA_eyeSegment(q,previous,next));
                float2 branch=next+float2(-.045,.045*cos(id*4.0+float(k)));
                distance=min(distance,SHA_eyeSegment(q,lerp(previous,next,.55),branch));
                previous=next;
            }
            veins=max(veins,1.0-smoothstep(.0008,.002+aa,distance));
        }
    }
    return veins;
}
float SHA_eyeLower(float x,float opening)
{
    float shape=pow(saturate(1.0-(x/.78)*(x/.78)),.8);
    return -.28*shape*opening;
}
float3 SHA_renderSharingan(float2 p,float loopValue)
{
    float cycle=frac(loopValue);
    float opening=smoothstep(.025,.14,cycle)*(1.0-smoothstep(.88,.98,cycle));
    float visibility=smoothstep(0,.025,cycle)*(1.0-smoothstep(.975,1.0,cycle));
    float phase=TAU*cycle;
    float2 worldP=p;
    p=SHA_eyeRotate(p,.14);
    float aa=max(fwidth(p.x),fwidth(p.y))*1.15+.0004;
    float sideShape=pow(saturate(1.0-(p.x/.78)*(p.x/.78)),.65);
    float upper=.30*sideShape*opening;
    float lower=SHA_eyeLower(p.x,opening);
    float socketDistance=max(max(p.y-upper,lower-p.y),abs(p.x)-.78);
    float socket=(1.0-smoothstep(-aa,aa,socketDistance))*smoothstep(.003,.03,opening);
    float edge=min(abs(p.y-upper),abs(p.y-lower));
    float edgeLimit=1.0-smoothstep(.77,.80,abs(p.x));
    float outline=(1.0-smoothstep(.004,.009+aa,edge))*edgeLimit;
    float halo=exp(-edge*70.0)*edgeLimit;
    float3 color=float3(.085,.0008,.002)*halo+float3(.36,.007,.018)*outline;

    // Slightly shaded sclera, no face or skin outside the isolated eye.
    float shading=saturate(1.0-.7*abs(p.x)-.45*abs(p.y)/.30);
    float3 sclera=lerp(float3(.36,.29,.25),float3(.77,.73,.62),shading);
    sclera=lerp(sclera,float3(.33,.018,.025),SHA_eyeVeins(p,aa)*.78);
    float2 irisPos=p-float2(.016*sin(phase),.008*sin(2.0*phase));
    float radius=length(irisPos);
    float irisMask=1.0-smoothstep(.305-aa,.305+aa,radius);
    float transition=smoothstep(.22,.39,cycle);
    float angle=TAU*smoothstep(.13,.77,cycle);
    float2 irisUV=SHA_eyeRotate(irisPos/.305,angle);
    float pattern=SHA_itachiPattern(irisUV,transition);
    float striation=.5+.5*sin(atan2(irisPos.y,irisPos.x)*100.0+radius*140.0);
    float red=.50+.28*saturate(1.0-radius/.305)+.04*striation;
    float3 iris=lerp(float3(.004,.001,.003),float3(red,.01,.034),pattern);
    float rim=1.0-smoothstep(.008,.019,abs(radius-.298));
    iris=lerp(iris,float3(.024,.0005,.003),rim*.85);
    float glint=exp(-dot(irisPos-float2(-.085,.125),irisPos-float2(-.085,.125))*3300.0);
    iris+=glint*float3(.26,.095,.10);
    float3 eyeColor=lerp(sclera,iris,irisMask);
    color=lerp(color,eyeColor,socket);
    color+=float3(.16,.001,.004)*outline;

    // Two blood trails grow downward in world-up coordinates, then fade
    // with the closing eye. Their reset occurs only while invisible.
    float bloodProgress=smoothstep(.34,.82,cycle);
    float bloodFade=smoothstep(.29,.35,cycle)*(1.0-smoothstep(.87,.98,cycle));
    [unroll] for(int j=0;j<2;++j)
    {
        float rootX=j==0 ? -.53 : .48;
        float rootY=SHA_eyeLower(rootX,opening)-.004;
        float2 worldRoot=SHA_eyeRotate(float2(rootX,rootY),-.14);
        rootX=worldRoot.x;
        rootY=worldRoot.y;
        float down=rootY-worldP.y;
        float extent=(j==0 ? .40 : .29)*bloodProgress;
        float path=rootX+.011*sin(down*17.0+float(j)*2.0)*smoothstep(0,.07,down);
        float width=(j==0 ? .014 : .011)*(1.0-.5*saturate(down/max(extent,.001)));
        width+=.003*pow(.5+.5*sin(down*55.0-phase*3.0),3.0);
        float trail=(1.0-smoothstep(width,width+aa,abs(worldP.x-path)))
                    *smoothstep(-.015,.005,down)*(1.0-smoothstep(extent-aa,extent+aa,down));
        float2 tip=float2(rootX+.011*sin(extent*17.0+float(j)*2.0),rootY-extent);
        float drop=1.0-smoothstep(.012,.016+aa,length((worldP-tip)*float2(1,.7)));
        trail=max(trail,drop*bloodProgress);
        float shine=exp(-pow((worldP.x-path+.004)/.003,2.0))*.1;
        color=lerp(color,float3(.33+shine,.004,.016),trail*bloodFade);
    }
    return saturate(color)*visibility;
}
void SHA_mainImage(out vec4 color,in vec2 fragCoord)
{
    float3 ray=skyDirFrag(fragCoord);
    const float elevation=50.0*PI/180.0;
    float front=dot(ray,float3(0,cos(elevation),sin(elevation)));
    float2 p=float2(ray.x,dot(ray,float3(0,-sin(elevation),cos(elevation))))/max(front,.001);
#ifdef SHARINGAN_PREVIEW
    p=(2.0*fragCoord-iResolution.xy)/iResolution.y*.75;
    front=1.0;
#endif
    float3 displayColor=0;
    if(front>.1 && abs(p.x)<1.0 && abs(p.y)<1.15)
        displayColor=SHA_renderSharingan(p,SHA_SHARINGAN_LOOP);
    float3 linearColor;
    [unroll] for(int k=0;k<3;++k)
        linearColor[k]=displayColor[k]<=.04045 ? displayColor[k]/12.92
            : pow((displayColor[k]+.055)/1.055,2.4);
    color=vec4(linearColor,1);
}

float3 SHA_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    SHA_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [6] Singularity  (from singularity.hlsl)
// =============================================================================
// Singularity -- adaptacao de "Singularity [381]" por @XorDev, 2025-03-06.
// Original: https://www.shadertoy.com/view/3csSWB
// CC BY-NC-SA 3.0 (padrao do Shadertoy; ver singularity.LICENSE.md).
// Mudancas (2026-09-09): GLSL -> HLSL; o plano de tela do original virou
// projecao estereografica do ceu com campo distante limitado; animacao
// fechada em loop; saida display-referred convertida para linear.
//
// O nucleo (skew de perspectiva, rotacao log-espiral, as 9 ondas, o anel de
// acrecao e a colorizacao) esta byte a byte na mesma ordem do original --
// so o de-onde-vem-o-p mudou.

#ifndef SIN_SING_LOOP
#define SIN_SING_LOOP iLoop
#endif

// Onde a singularidade fica no ceu. Convencao Z-up (Source).
#ifndef SIN_SING_ELEVATION
#define SIN_SING_ELEVATION 27.0
#endif
#ifndef SIN_SING_AZIMUTH
#define SIN_SING_AZIMUTH 0.0
#endif

// Quanto do plano do original cabe na abobada. >1 ENCOLHE o objeto no ceu
// (para o mesmo angulo, amostra mais longe do centro do shader).
// 1.0 = o disco ocupa ~106 graus de ceu, que le como "o mundo inteiro e o
// buraco negro"; 1.40 poe ele em ~79 graus, escolhido no preview.
#ifndef SIN_SING_SCALE
#define SIN_SING_SCALE 1.40
#endif

// Voltas do espiral e ciclos da turbulencia por ciclo do flipbook. O original
// gira a 0.2 rad/s e ondula a 1.0 rad/s (razao 1:5); num loop de poucos
// segundos essa razao vira fervura. Os dois sao inteiros, entao QUALQUER par
// fecha a costura -- e so escolha de ritmo. Ver singularity.LICENSE.md.
//
// SPIN_TURNS 0 e deliberado: o espiral fica PARADO no ceu e so a turbulencia
// anda. Sem isso o disco inteiro gira, e num loop curto a volta chama atencao.
#ifndef SIN_SING_SPIN_TURNS
#define SIN_SING_SPIN_TURNS 0.0
#endif
#ifndef SIN_SING_WAVE_CYCLES
#define SIN_SING_WAVE_CYCLES 3.0
#endif

// Teto do raio no plano do shader. O campo distante do original cresce como
// exp(0.6*c.x): sem teto, a metade +diagonal da esfera estoura em branco puro.
// tanh e identidade perto do centro, entao nao dobra nada do disco.
#ifndef SIN_SING_PLANE_LIMIT
#define SIN_SING_PLANE_LIMIT 3.0
#endif

// Banda angular (graus) onde o campo apaga para espaco vazio. Existe porque
// uma imagem 2D nao periodica nao cobre a esfera: sem isto, o antipoda vira um
// ponto de pinca onde todo o circulo externo colapsa. Apagando antes, a regiao
// fica preta uniforme e a descontinuidade deixa de existir.
#ifndef SIN_SING_FADE_BEGIN
#define SIN_SING_FADE_BEGIN 105.0
#endif
#ifndef SIN_SING_FADE_END
#define SIN_SING_FADE_END 155.0
#endif

void SIN_mainImage( out vec4 color, in vec2 fragCoord )
{
    float2 p;
    float theta;

#ifdef SING_PREVIEW
    // Enquadramento original do ShaderToy, para conferir o porte contra a
    // referencia. Nao usado no bake.
    p = ( fragCoord + fragCoord - iResolution.xy ) / iResolution.y / 0.7;
    theta = 0.0;
#else
    float3 ray = skyDirFrag( fragCoord );

    const float elevation = PI * SIN_SING_ELEVATION / 180.0;
    const float azimuth   = PI * SIN_SING_AZIMUTH / 180.0;
    float3 center = float3( cos( elevation ) * cos( azimuth ),
                            cos( elevation ) * sin( azimuth ),
                            sin( elevation ) );
    // Base tangente com Z do mundo como referencia de "cima": o objeto nao
    // rola conforme muda a elevacao.
    float3 right = normalize( cross( float3( 0.0, 0.0, 1.0 ), center ) );
    float3 up    = cross( center, right );

    float2 tangent = float2( dot( ray, right ), dot( ray, up ) );
    float  sine    = length( tangent );
    theta = atan2( sine, dot( ray, center ) );
    float2 unit = sine > 1e-6 ? tangent / sine : float2( 1.0, 0.0 );

    // Estereografica: conforme, entao o espiral e o anel guardam EXATAMENTE a
    // forma do original perto do centro -- que e o que se olha. Uma azimutal
    // equidistante (theta linear) seria mais barata e esmagaria o disco.
    float radius = 2.0 * tan( min( theta, PI * 0.999 ) * 0.5 ) * SIN_SING_SCALE;
    p = unit * SIN_SING_PLANE_LIMIT * tanh( radius / SIN_SING_PLANE_LIMIT );
#endif

    // --- daqui para baixo e o shader do Xor, so reordenado para HLSL ---

    // Vetor diagonal do skew. GLSL "v * mat2(a,b,c,d)" = (v.x*a+v.y*b,
    // v.x*c+v.y*d): as mat2 do original sao column-major, entao as linhas
    // abaixo ja estao transpostas.
    const float2 d = float2( -1.0, 1.0 );
    float2 b = p - 0.2 * d;
    float  k = 0.1 + 0.2 / max( dot( b, b ), 1e-6 );
    float2 c = float2( p.x + p.y, ( p.y - p.x ) / k );

    float a = max( dot( c, c ), 1e-12 );

    // cos(t+33) ~ -sin(t) e cos(t+11) ~ +sin(t): o original monta a rotacao
    // com essas constantes, e elas sao levemente fora de fase de proposito.
    // Mantidas cruas -- trocar por -sin/+sin muda a assimetria do espiral.
    float angle = 0.5 * log( a ) + TAU * SIN_SING_SPIN_TURNS * frac( SIN_SING_LOOP );
    float2 v = float2( c.x * cos( angle )        + c.y * cos( angle + 33.0 ),
                       c.x * cos( angle + 11.0 ) + c.y * cos( angle ) ) * 5.0;

    // Fase das ondas: no original e iTime cru; aqui fecha em N ciclos.
    float wave = TAU * SIN_SING_WAVE_CYCLES * frac( SIN_SING_LOOP );

    float2 w = float2( 0.0, 0.0 );
    // O for do original e "i = .2; i++ < 9.", com o corpo vendo i = 1.2 .. 9.2
    // (9 passadas) e o acumulo de w acontecendo DEPOIS do corpo.
    float i = 0.2;
    [loop] for ( int step = 0; step < 9; ++step )
    {
        i += 1.0;
        v += 0.7 * sin( v.yx * i + wave ) / i + 0.5;
        w += 1.0 + sin( v );
    }

    // Raio do disco de acrecao. 3.+d = (2,4).
    float ring = length( sin( v / 0.3 ) * 0.4 + c * float2( 2.0, 4.0 ) );

    float4 numerator = exp( c.x * float4( 0.6, -0.4, -1.0, 0.0 ) );
    float4 denominator = float4( w.x, w.y, w.y, w.x )        // coloracao das ondas
                       * ( 2.0 + ring * ring / 4.0 - ring )  // brilho do disco
                       * ( 0.5 + 1.0 / a )                   // escuridao do centro
                       * ( 0.03 + abs( length( p ) - 0.7 ) );// realce da borda
    float3 display = saturate( 1.0 - exp( -numerator / max( denominator, 1e-6 ) ) ).rgb;

#ifdef SING_PREVIEW
    float fade = 1.0;
#else
    float fade = 1.0 - smoothstep( PI * SIN_SING_FADE_BEGIN / 180.0,
                                   PI * SIN_SING_FADE_END / 180.0, theta );
#endif

    // A saida do ShaderToy ja e display-referred, e o skyrender codifica
    // linear -> sRGB no PNG. Sem desfazer aqui, a gamma entra duas vezes e o
    // preto do centro sobe para cinza.
    float3 linear_color;
    [unroll] for ( int channel = 0; channel < 3; ++channel )
        linear_color[channel] = display[channel] <= 0.04045
            ? display[channel] / 12.92
            : pow( ( display[channel] + 0.055 ) / 1.055, 2.4 );

    color = vec4( max( linear_color, 0.0 ) * fade, 1.0 );
}

float3 SIN_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    SIN_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [7] Nebula  (from nebula.hlsl)
// =============================================================================
// Nebulosa — design de ceu para o skyrender.
//
// LOOP COSTURADO: a animacao nao usa iTime, usa iLoop (0..1 ao longo do set).
// O movimento vem de um deslocamento que percorre um CIRCULO — cos/sin de
// TAU*iLoop — entao no ultimo quadro o campo voltou exatamente ao estado do
// primeiro. Num flipbook isso e obrigatorio: com iTime linear o ceu daria um
// solavanco visivel toda vez que o ciclo reiniciasse.
//
// Disponivel: skyDir(uv), skyDirFrag(fragCoord), iLoop, iTime, iFrame,
//             iFrameCount, iResolution, TAU, PI

float NEB_hash13( float3 p )
{
    p = frac( p * 0.1031 );
    p += dot( p, p.yzx + 33.33 );
    return frac( ( p.x + p.y ) * p.z );
}

float NEB_noise3( float3 p )
{
    float3 i = floor( p );
    float3 f = frac( p );
    f = f * f * ( 3.0 - 2.0 * f );

    float n000 = NEB_hash13( i + float3( 0, 0, 0 ) );
    float n100 = NEB_hash13( i + float3( 1, 0, 0 ) );
    float n010 = NEB_hash13( i + float3( 0, 1, 0 ) );
    float n110 = NEB_hash13( i + float3( 1, 1, 0 ) );
    float n001 = NEB_hash13( i + float3( 0, 0, 1 ) );
    float n101 = NEB_hash13( i + float3( 1, 0, 1 ) );
    float n011 = NEB_hash13( i + float3( 0, 1, 1 ) );
    float n111 = NEB_hash13( i + float3( 1, 1, 1 ) );

    return lerp( lerp( lerp( n000, n100, f.x ), lerp( n010, n110, f.x ), f.y ),
                 lerp( lerp( n001, n101, f.x ), lerp( n011, n111, f.x ), f.y ), f.z );
}

// FBM com deslocamento circular por oitava. Cada oitava anda no seu proprio
// circulo, com raio e fase diferentes — da a sensacao de camadas se movendo
// uma sobre a outra sem que nenhuma quebre o loop.
float NEB_fbm( float3 p, float phase )
{
    float sum = 0.0;
    float amp = 0.5;
    float radius = 0.35;

    [unroll]
    for ( int o = 0; o < 5; ++o )
    {
        float a = phase + float( o ) * 1.7;
        float3 drift = float3( cos( a ), sin( a ), cos( a * 0.5 ) ) * radius;
        sum += amp * NEB_noise3( p + drift );
        p *= 2.02;
        amp *= 0.5;
        radius *= 0.75;
    }
    return sum;
}

void NEB_mainImage( out vec4 fragColor, in vec2 fragCoord )
{
    float3 dir = skyDirFrag( fragCoord );
    float phase = TAU * iLoop;

    // --- fundo: gradiente do horizonte ao zenite -----------------------------
    float up = saturate( dir.z * 0.5 + 0.5 );
    float3 horizon = float3( 0.055, 0.035, 0.095 );
    float3 zenith  = float3( 0.008, 0.010, 0.030 );
    float3 col = lerp( horizon, zenith, pow( up, 0.65 ) );

    // --- nebulosa ------------------------------------------------------------
    // Duas camadas em escalas diferentes: a grande define a forma, a fina da
    // o filamento. A segunda usa a primeira como dominio (domain warping), que
    // e o que faz a nuvem parecer esticada em vez de manchada.
    float base = NEB_fbm( dir * 2.1, phase );
    float warp = NEB_fbm( dir * 4.3 + base * 1.4, phase + 2.1 );

    // Limiar alto de proposito: sem ele o FBM (que tende a 0.5) cobre a esfera
    // inteira e o resultado vira uma mancha uniforme, sem ceu limpo entre os
    // bracos. O expoente puxa o contraste de volta depois do corte.
    float density = saturate( warp * 2.3 - 0.95 );
    density = pow( density, 1.6 );

    // Cor vem de um campo PROPRIO, em escala baixa e fase deslocada — nao do
    // mesmo 'base' da forma. Amarrar cor a densidade era o que fazia tudo cair
    // na mesma faixa de magenta.
    float tint = NEB_fbm( dir * 1.3 + 11.7, phase + 4.2 );
    // O FBM tem media ~0.48; cortar em 0.35 jogava quase tudo para o lado
    // quente e o azul nunca aparecia. Cortando ACIMA da media, as duas cores
    // dividem a esfera.
    tint = saturate( ( tint - 0.50 ) * 3.6 );

    float3 cool = float3( 0.12, 0.45, 0.98 );
    float3 warm = float3( 0.85, 0.13, 0.50 );
    float3 nebula = lerp( cool, warm, tint );

    // Nucleos quentes so nos picos de densidade.
    nebula += float3( 1.0, 0.62, 0.28 ) * pow( density, 4.0 ) * 0.45;

    // Ganho baixo de proposito. Com 1.6 o canal vermelho saturava em quase toda
    // area densa: tudo virava dourado clipado e o azul da rampa nunca aparecia.
    // O problema era EXPOSICAO, nao a escolha de cor.
    col += nebula * density * 0.95;

    // --- estrelas ------------------------------------------------------------
    // Grade quantizada na direcao: cada celula acende ou nao. O cintilar usa
    // harmonico INTEIRO de iLoop, senao quebraria a costura do ciclo.
    float3 cell = floor( dir * 260.0 );
    float star = NEB_hash13( cell );
    star = pow( saturate( star - 0.9825 ) * 57.0, 3.0 );

    float twinkle = 0.65 + 0.35 * sin( TAU * iLoop * 3.0 + NEB_hash13( cell + 7.3 ) * TAU );
    float3 star_tint = lerp( float3( 0.75, 0.85, 1.0 ), float3( 1.0, 0.85, 0.65 ),
                             NEB_hash13( cell + 19.1 ) );

    // Estrela atras da nebulosa densa fica encoberta.
    col += star * twinkle * star_tint * saturate( 1.0 - density * 1.6 );

    // --- acabamento ----------------------------------------------------------
    // Escurece perto do horizonte: sem isto a metade de baixo compete com o
    // mapa e o ceu perde profundidade.
    col *= smoothstep( -0.35, 0.15, dir.z ) * 0.85 + 0.15;

    fragColor = vec4( col, 1.0 );
}

float3 NEB_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    NEB_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [8] Vortex  (from vortex.hlsl)
// =============================================================================
// Vortex — volumetrico de poucos passos, adaptado para CEU (equiretangular).
//
// Implementacao propria da tecnica descrita publicamente em shaders do genero
// "abstract vortex": raymarch curto por um volume de ruido VTX_gyroid, glow
// acumulado por passo, cor iterativa e tonemap ACES.
//
// DIFERENCA IMPORTANTE em relacao ao original de tela: la a camera VOA por um
// tunel. Aqui o observador esta parado no centro e olha em volta, entao o
// "tunel" vira um EIXO do ceu — o vortice aparece no zenite e no nadir, e o
// horizonte fica sendo a parede. Enquadramento diferente, mesma linguagem.
//
// LOOP COSTURADO: o VTX_gyroid tem periodo 2*PI. Deslocando o volume exatamente um
// periodo ao longo do set, o ultimo quadro coincide com o primeiro. Por isso a
// animacao usa iLoop e nao iTime.

float2 VTX_rot2( float2 v, float a )
{
    float s = sin( a ), c = cos( a );
    return float2( c * v.x - s * v.y, s * v.x + c * v.y );
}

// Aproximacao ACES de Narkowicz. Segura as altas do glow acumulado sem lavar a
// cor; sem tonemap o volumetrico satura em branco assim que soma alguns passos.
float3 VTX_aces( float3 x )
{
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate( ( x * ( a * x + b ) ) / ( x * ( c * x + d ) + e ) );
}

// Gyroid: superficie triplamente periodica. Periodo 2*PI em cada eixo — e essa
// periodicidade que torna o loop costurado possivel de graca.
float VTX_gyroid( float3 p )
{
    return dot( sin( p ), cos( p.yzx ) );
}

void VTX_mainImage( out vec4 fragColor, in vec2 fragCoord )
{
    float3 rd = skyDirFrag( fragCoord );
    float phase = TAU * iLoop;

    float3 col = float3( 0.0, 0.0, 0.0 );

    // Poucos passos de proposito: a profundidade vem do movimento, da
    // turbulencia e do contraste de cor, nao de resolver o volume.
    const int steps = 14;
    float t = 0.35;

    [loop]
    for ( int i = 0; i < steps; ++i )
    {
        float3 p = rd * t;

        // Deslocamento de exatamente um periodo do VTX_gyroid ao longo do ciclo.
        p.z += phase;

        // Torcao dependente da distancia: e o que cria o vortice. Sem isto o
        // volume e so uma nuvem; com isto ele espirala em torno do eixo Z.
        // A rotacao usa 'phase' INTEIRO (uma volta completa por ciclo). Com
        // phase*0.5 dava meia volta e o ultimo quadro nao emendava no primeiro.
        p.xy = VTX_rot2( p.xy, t * 0.45 + phase );

        // Turbulencia. O abs() e o que salva a costura aqui: deslocar p.z de
        // 2*PI inverte o sinal do seno, e o modulo devolve o mesmo valor.
        float turb = abs( sin( p.z * 0.5 + phase ) );

        // Escalas 1 e 2, NAO 1.35 e 2.71. O VTX_gyroid tem periodo 2*PI, mas quem
        // decide a costura e o argumento JA ESCALADO: com escala 1.35 o passo
        // de 2*PI em p.z virava 2.7*PI, que nao e periodo, e o ciclo dava um
        // salto visivel ao reiniciar. Escala inteira mantem o periodo.
        float d = VTX_gyroid( p ) + 0.5 * VTX_gyroid( p * 2.0 + turb );

        // Piso baixo com inclinacao alta: da filamento nitido (brilho forte so
        // onde d cruza zero) em vez de nevoa uniforme. E o piso, nao o ganho
        // global, que controla o contraste deste shader.
        float s = abs( d ) * 1.6 + 0.10;

        // Cor iterativa. A fase por passo tem que percorrer MENOS de uma volta
        // ao longo do raymarch: com 0.42 por passo, 14 passos varriam ~5.9 rad
        // e os tres canais somavam o mesmo valor — a cor se cancelava e sobrava
        // cinza. Com 0.16 a varredura fica em ~2.2 rad e a paleta sobrevive.
        float radial = length( p.xy ) * 0.55;
        float3 tone = 1.0 + sin( float3( 3.4, 1.7, 0.0 ) + float( i ) * 0.16 + radial );

        // Atenuacao com a distancia: sem ela os 14 passos pesam igual e a
        // imagem perde profundidade, virando uma media.
        col += tone / s * exp( -t * 0.22 );

        t += 0.30;
    }

    // Ganho global — o botao para ajustar o brilho geral. Mexa aqui primeiro.
    col *= 0.020;

    // Fundo frio para o volume ter contra o que contrastar. O gradiente segue o
    // eixo do vortice (z), reforcando a leitura de zenite/nadir.
    float up = saturate( rd.z * 0.5 + 0.5 );
    float3 bg = lerp( float3( 0.030, 0.020, 0.055 ),
                      float3( 0.004, 0.008, 0.022 ), pow( up, 0.6 ) );
    col += bg;

    fragColor = vec4( VTX_aces( col ), 1.0 );
}

float3 VTX_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    VTX_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [9] Black Hole  (from blackhole.hlsl)
// =============================================================================
// Buraco negro — disco de acrecao com lente gravitacional, para CEU.
//
// Implementacao propria da tecnica classica: integracao de geodesica de
// Schwarzschild pela aproximacao a = -1.5*h^2*r/|r|^5, disco de acrecao com
// gradiente de temperatura, feixe Doppler e anel de fotons.
//
// POR QUE ISTO FUNCIONA COMO SKYBOX: a lente gravitacional depende da posicao
// do observador. Um skybox e visto de um ponto fixo: a base geodesica e fixa,
// com turbulencia ARTISTICA periodica aplicada so ao fundo estelar. A sombra
// permanece ancorada no ceu do mapa quando o jogador vira a cabeca.
//
// CUSTO: e o shader mais caro daqui. Cada pixel integra a geodesica passo a
// passo. Em 2048x1024 conte alguns segundos POR QUADRO. Baixe BHO_STEPS para
// iterar o design e suba so no render final.
//
// ENQUADRAMENTO: a camera fisica continua acima do disco. Rotacionamos os
// raios do panorama para colocar o centro a 45 graus ACIMA do horizonte,
// preservando a inclinacao aparente do disco e a lente gravitacional.
// Qualidade final: panorama 4096x2048, 120 quadros.

#define BHO_STEPS      380
#define BHO_DT         0.0775
#define BHO_HORIZON    1.0     // raio de Schwarzschild em unidades do shader
#define BHO_DISK_IN    2.6
#define BHO_DISK_OUT   11.0
#define BHO_CAM_POS    float3( 0.0, -11.5, 1.9 )
#define BHO_ESCAPE     70.0

// Override apenas para testes offline de costura. Toda animacao e periodica.
#ifndef BHO_GARGANTUA_LOOP
#define BHO_GARGANTUA_LOOP iLoop
#endif

float3 BHO_rotate_axis( float3 v, float3 axis, float angle )
{
    float c = cos( angle ), s = sin( angle );
    return v * c + cross( axis, v ) * s + axis * dot( axis, v ) * ( 1.0 - c );
}

// Turbulencia artistica sobre o fundo ja lenteado; nao move a sombra/disco.
// Decai fora da vizinhanca do buraco negro e fecha com harmonicos inteiros.
float3 BHO_animated_lens( float3 bent, float3 view_ray )
{
    float phase = TAU * BHO_GARGANTUA_LOOP;
    float3 axis = normalize( -BHO_CAM_POS );
    float facing = dot( view_ray, axis );
    float radius = length( cross( view_ray, axis ) );
    float influence = ( 1.0 - smoothstep( 0.20, 0.85, radius ) )
                    * smoothstep( 0.0, 0.5, facing );
    float swirl = influence * ( 0.045 * sin( phase - radius * 9.0 )
                              + 0.018 * sin( 2.0 * phase + radius * 15.0 ) );
    bent = BHO_rotate_axis( bent, axis, swirl );
    // Onda radial suave: estrelas comprimem/expandem entre os arcos.
    float ripple = influence * 0.010 * sin( phase * 2.0 - radius * 22.0 );
    float3 radial_axis = cross( view_ray, axis );
    radial_axis /= max( length( radial_axis ), 0.0001 );
    return normalize( BHO_rotate_axis( bent, radial_axis, ripple ) );
}

float BHO_hash13( float3 p )
{
    p = frac( p * 0.1031 );
    p += dot( p, p.yzx + 33.33 );
    return frac( ( p.x + p.y ) * p.z );
}

float BHO_noise3( float3 p )
{
    float3 i = floor( p );
    float3 f = frac( p );
    f = f * f * ( 3.0 - 2.0 * f );
    float n000 = BHO_hash13( i + float3( 0, 0, 0 ) ), n100 = BHO_hash13( i + float3( 1, 0, 0 ) );
    float n010 = BHO_hash13( i + float3( 0, 1, 0 ) ), n110 = BHO_hash13( i + float3( 1, 1, 0 ) );
    float n001 = BHO_hash13( i + float3( 0, 0, 1 ) ), n101 = BHO_hash13( i + float3( 1, 0, 1 ) );
    float n011 = BHO_hash13( i + float3( 0, 1, 1 ) ), n111 = BHO_hash13( i + float3( 1, 1, 1 ) );
    return lerp( lerp( lerp( n000, n100, f.x ), lerp( n010, n110, f.x ), f.y ),
                 lerp( lerp( n001, n101, f.x ), lerp( n011, n111, f.x ), f.y ), f.z );
}

float BHO_fbm3( float3 p )
{
    float s = 0.0, a = 0.5;
    [unroll] for ( int o = 0; o < 4; ++o ) { s += a * BHO_noise3( p ); p *= 2.03; a *= 0.5; }
    return s;
}

float3 BHO_aces( float3 x )
{
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate( ( x * ( a * x + b ) ) / ( x * ( c * x + d ) + e ) );
}

// Fundo estelar. E ele que revela a lente: as estrelas atras do buraco negro
// aparecem arrastadas em anel, e isso so acontece porque amostramos com a
// direcao JA DESVIADA no fim da integracao.
float3 BHO_stars( float3 dir )
{
    float3 cell = floor( dir * 340.0 );
    float s = BHO_hash13( cell );
    s = pow( saturate( s - 0.9885 ) * 88.0, 3.0 );
    float3 tint = lerp( float3( 0.72, 0.82, 1.0 ), float3( 1.0, 0.88, 0.70 ),
                        BHO_hash13( cell + 21.7 ) );

    // Cada estrela conserva sua identidade e pulsa em uma fase propria.
    float phase = TAU * BHO_GARGANTUA_LOOP;
    float seed = TAU * BHO_hash13( cell + 47.3 );
    float twinkle = 0.88 + 0.16 * sin( phase + seed )
                         + 0.06 * sin( 2.0 * phase - seed );

    // Poeira galactica fraca, so para o fundo nao ser preto puro.
    float dust = BHO_fbm3( dir * 3.1 ) * 0.5;
    float3 haze = float3( 0.020, 0.022, 0.040 ) * saturate( dust * 1.6 - 0.35 );

    return s * tint * 1.6 * twinkle + haze;
}

// Emissao do disco no ponto de cruzamento.
float3 BHO_disk_sample( float3 hit, float3 ray_dir )
{
    float r = length( hit.xy );
    float ang = atan2( hit.y, hit.x );

    // Normalizado 0..1 do raio interno ao externo.
    float u = saturate( ( r - BHO_DISK_IN ) / ( BHO_DISK_OUT - BHO_DISK_IN ) );

    // Mistura duas rotacoes de voltas INTEIRAS: cisalhamento continuo no
    // raio sem perder a costura nem criar saltos nas bordas dos aneis.
    float phase = TAU * BHO_GARGANTUA_LOOP;
    float rate = max( 1.0, 7.0 / pow( max( r, 0.001 ) * 0.35, 1.5 ) );
    float turns = floor( rate );
    float spin = ang + phase * turns;
    float spin_next = ang + phase * ( turns + 1.0 );

    // Filamentos: ruido em coordenadas polares esticado no angulo.
    float3 q = float3( cos( spin ) * r, sin( spin ) * r, 0.0 );
    float3 q_next = float3( cos( spin_next ) * r, sin( spin_next ) * r, 0.0 );
    float fil = BHO_fbm3( q * 1.15 + float3( 0.0, 0.0, r * 2.0 ) );
    float fil_next = BHO_fbm3( q_next * 1.15 + float3( 0.0, 0.0, r * 2.0 ) );
    fil = lerp( fil, fil_next, smoothstep( 0.0, 1.0, frac( rate ) ) );
    fil = saturate( fil * 1.7 - 0.35 );

    // Frentes espirais de plasma e ondas viajantes, legiveis no flipbook.
    float spiral = pow( 0.5 + 0.5 * sin( 3.0 * ang - r * 1.65 - 2.0 * phase
                                       + 0.55 * sin( ang + r - phase ) ), 3.0 );
    float flow = 0.83 + 0.42 * spiral
                     + 0.09 * sin( r * 5.0 + 2.0 * ang - 3.0 * phase );

    // Gradiente de temperatura: interno quente/azulado, externo frio/alaranjado.
    float3 hot  = float3( 1.00, 0.94, 0.82 );
    float3 mid  = float3( 1.00, 0.62, 0.25 );
    float3 cold = float3( 0.62, 0.20, 0.06 );
    float3 tint = u < 0.45 ? lerp( hot, mid, u / 0.45 )
                           : lerp( mid, cold, ( u - 0.45 ) / 0.55 );

    // Brilho cai com o raio (aproximacao do perfil de temperatura).
    float bright = pow( 1.0 - u, 2.2 ) * 1.7 + 0.08;

    // Feixe Doppler: o lado do disco que vem na direcao do observador fica
    // muito mais brilhante. E o detalhe que faz a imagem parecer Gargantua e
    // nao um anel simetrico de plastico.
    float3 orbit = normalize( float3( -hit.y, hit.x, 0.0 ) );
    float beam = dot( orbit, -ray_dir );
    float doppler = pow( saturate( 0.5 + 0.5 * beam ), 3.0 ) * 3.2 + 0.18;

    // Borda interna: anel de fotons, fino e muito quente.
    float photon = smoothstep( BHO_DISK_IN + 0.55, BHO_DISK_IN, r ) * 2.0;

    float shimmer = 0.94 + 0.06 * sin( 4.0 * ang - 2.0 * phase );
    return tint * bright * doppler * ( 0.28 + fil * 1.2 ) * flow
         + hot * photon * shimmer;
}

void BHO_mainImage( out vec4 fragColor, in vec2 fragCoord )
{
    float3 rd = skyDirFrag( fragCoord );

    // Sem esta rotacao, -BHO_CAM_POS aponta 9.38 graus abaixo do horizonte.
    // Inversa de Rx(elevation + camera_pitch): o centro passa para +45 graus
    // no panorama Z-up. A rotacao nao depende de iLoop, evitando deriva.
    const float elevation = PI * 0.25;
    const float camera_pitch = atan2( BHO_CAM_POS.z, length( BHO_CAM_POS.xy ) );
    const float angle = elevation + camera_pitch;
    const float c = cos( angle ), s = sin( angle );
    rd = float3( rd.x, c * rd.y + s * rd.z, -s * rd.y + c * rd.z );

    float3 pos = BHO_CAM_POS;
    float3 dir = rd;

    // Momento angular do foton: constante da geodesica, calculado uma vez.
    float3 hvec = cross( pos, dir );
    float h2 = dot( hvec, hvec );

    float3 col = float3( 0.0, 0.0, 0.0 );
    float trans = 1.0;   // quanto do fundo ainda passa
    bool captured = false;

    [loop]
    for ( int i = 0; i < BHO_STEPS; ++i )
    {
        float3 prev = pos;

        // Aproximacao de Schwarzschild: a curvatura puxa o raio para o centro
        // com peso h^2/r^5. Newton sozinho nao produz o anel de fotons.
        float r2 = dot( pos, pos );
        float3 acc = -1.5 * h2 * pos / ( r2 * r2 * sqrt( r2 ) );

        dir += acc * BHO_DT;
        pos += dir * BHO_DT;

        float r = length( pos );

        if ( r < BHO_HORIZON )
        {
            captured = true;
            break;
        }

        // Cruzou o plano do disco entre o passo anterior e este.
        if ( prev.z * pos.z < 0.0 )
        {
            float k = prev.z / ( prev.z - pos.z );
            float3 hit = lerp( prev, pos, k );
            float rr = length( hit.xy );

            if ( rr > BHO_DISK_IN && rr < BHO_DISK_OUT )
            {
                // Opacidade cresce para dentro: o disco e mais denso perto.
                float u = saturate( ( rr - BHO_DISK_IN ) / ( BHO_DISK_OUT - BHO_DISK_IN ) );
                float opacity = ( 1.0 - u ) * 0.85 + 0.10;

                col += BHO_disk_sample( hit, normalize( dir ) ) * trans * opacity;
                trans *= ( 1.0 - opacity );
            }
        }

        if ( r > BHO_ESCAPE )
        {
            break;
        }
    }

    // O fundo entra com a direcao DESVIADA — e daqui que vem o arrasto das
    // estrelas em torno da sombra.
    if ( !captured )
    {
        col += BHO_stars( BHO_animated_lens( normalize( dir ), rd ) ) * trans;
    }

    // Halo tenue em volta da sombra, no lugar do bloom multi-pass do original.
    // Aqui nao ha segundo passe: o skyrender e single-pass, entao o brilho tem
    // de ser emitido, nao borrado depois.
    float3 to_hole = normalize( -BHO_CAM_POS );
    float rim = pow( saturate( dot( rd, to_hole ) ), 90.0 );
    if ( !captured )
        col += float3( 0.85, 0.72, 0.52 ) * rim * 0.25;

    fragColor = vec4( BHO_aces( col * 0.95 ), 1.0 );
}

float3 BHO_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    BHO_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [10] Cyberwave  (from cyberwave.hlsl)
// =============================================================================
// Cyberwave — céu procedural original para o skyrender.
//
// Estética: cidade distante em silhueta, névoa azul/roxa e malha neon no
// hemisfério inferior. A animação usa apenas iLoop, então o quadro final
// coincide com o inicial quando o animated skybox volta ao começo.

float CYB_hash11( float p )
{
    return frac( sin( p * 127.1 + 311.7 ) * 43758.5453123 );
}

float CYB_hash13( float3 p )
{
    p = frac( p * 0.1031 );
    p += dot( p, p.yzx + 33.33 );
    return frac( ( p.x + p.y ) * p.z );
}

float CYB_value_noise( float3 p )
{
    float3 i = floor( p );
    float3 f = frac( p );
    f = f * f * ( 3.0 - 2.0 * f );

    float n000 = CYB_hash13( i );
    float n100 = CYB_hash13( i + float3( 1, 0, 0 ) );
    float n010 = CYB_hash13( i + float3( 0, 1, 0 ) );
    float n110 = CYB_hash13( i + float3( 1, 1, 0 ) );
    float n001 = CYB_hash13( i + float3( 0, 0, 1 ) );
    float n101 = CYB_hash13( i + float3( 1, 0, 1 ) );
    float n011 = CYB_hash13( i + float3( 0, 1, 1 ) );
    float n111 = CYB_hash13( i + float3( 1, 1, 1 ) );

    return lerp( lerp( lerp( n000, n100, f.x ), lerp( n010, n110, f.x ), f.y ),
                 lerp( lerp( n001, n101, f.x ), lerp( n011, n111, f.x ), f.y ), f.z );
}

float CYB_fog_field( float3 p, float phase )
{
    float value = 0.0;
    float amplitude = 0.55;

    [unroll]
    for ( int octave = 0; octave < 4; ++octave )
    {
        const float angle = phase * ( 0.22 + octave * 0.07 ) + octave * 1.73;
        const float3 drift = float3( cos( angle ), sin( angle ), cos( angle * 0.7 ) )
            * ( 0.28 / ( octave + 1.0 ) );
        value += amplitude * CYB_value_noise( p + drift );
        p = p * 2.03 + float3( 4.7, 1.9, 8.1 );
        amplitude *= 0.5;
    }

    return value;
}

float CYB_neon_grid( float coordinate, float width )
{
    const float edge = min( frac( coordinate ), 1.0 - frac( coordinate ) );
    return 1.0 - smoothstep( width, width * 2.0, edge );
}

void CYB_mainImage( out vec4 fragColor, in vec2 fragCoord )
{
    const float3 dir = skyDirFrag( fragCoord );
    const float phase = TAU * iLoop;

    // --- atmosfera ---------------------------------------------------------
    const float horizon = exp( -abs( dir.z ) * 7.0 );
    const float upper = saturate( dir.z * 0.65 + 0.28 );
    float3 color = lerp( float3( 0.006, 0.004, 0.025 ),
                         float3( 0.022, 0.010, 0.070 ), upper );
    color += float3( 0.11, 0.035, 0.28 ) * horizon * 0.48;
    color += float3( 0.03, 0.16, 0.50 ) * horizon * 0.25;

    // Névoa com deslocamento circular: o ciclo fecha sem salto visível.
    const float3 fog_pos = dir * 3.4 + float3( cos( phase ) * 0.55,
                                                sin( phase ) * 0.45,
                                                cos( phase * 2.0 ) * 0.18 );
    const float fog = saturate( ( CYB_fog_field( fog_pos, phase ) - 0.43 ) * 2.4 );
    const float fog_mask = fog * horizon * smoothstep( -0.16, 0.30, dir.z );
    const float tint_wave = 0.5 + 0.5 * sin( phase + dir.x * 4.0 + dir.y * 3.0 );
    color += lerp( float3( 0.10, 0.28, 0.95 ), float3( 0.85, 0.08, 0.74 ), tint_wave )
        * fog_mask * 0.52;

    // --- skyline procedural ------------------------------------------------
    const float azimuth = atan2( dir.y, dir.x ) / TAU + 0.5;
    const float block = floor( azimuth * 190.0 );
    const float local_x = frac( azimuth * 190.0 );
    const float height = 0.018 + CYB_hash11( block ) * 0.095
        + step( 0.91, CYB_hash11( block + 17.0 ) ) * 0.12;
    const float roof = 1.0 - smoothstep( height - 0.010, height + 0.010, dir.z );
    const float building_band = smoothstep( -0.16, -0.04, dir.z )
        * ( 1.0 - smoothstep( height - 0.010, height + 0.012, dir.z ) );
    const float windows = step( 0.72, CYB_hash11( floor( local_x * 8.0 ) + block * 13.0
                                                + floor( ( dir.z + 0.16 ) * 130.0 ) ) );
    color = lerp( color, float3( 0.004, 0.004, 0.014 ), saturate( building_band + roof * 0.35 ) );
    color += float3( 0.10, 0.32, 0.90 ) * windows * building_band * 0.24;

    // --- plano da grade ----------------------------------------------------
    if ( dir.z < -0.012 )
    {
        // Interseção do raio com um plano abaixo do observador. Perto do
        // horizonte, depth cresce e as linhas convergem naturalmente.
        const float2 ground = dir.xy / max( -dir.z, 0.012 );
        const float depth = length( ground );
        const float line_width = 0.008 + depth * 0.00055;
        const float major = max( CYB_neon_grid( ground.x * 0.43, line_width ),
                                 CYB_neon_grid( ground.y * 0.43, line_width ) );
        const float minor = max( CYB_neon_grid( ground.x * 2.15, line_width * 0.36 ),
                                 CYB_neon_grid( ground.y * 2.15, line_width * 0.36 ) );
        const float fade = exp( -depth * 0.043 ) * smoothstep( -0.02, -0.20, dir.z );
        const float pulse = 0.78 + 0.22 * sin( phase * 2.0 - depth * 0.20 );

        color = lerp( color, float3( 0.004, 0.002, 0.020 ), fade * 0.82 );
        color += float3( 0.72, 0.04, 0.95 ) * major * fade * pulse * 1.25;
        color += float3( 0.03, 0.30, 1.00 ) * minor * fade * pulse * 0.34;
    }

    // Pontos luminosos altos ajudam a escala sem competir com a cidade.
    const float3 star_cell = floor( dir * 190.0 );
    const float star = pow( saturate( CYB_hash13( star_cell ) - 0.991 ) * 112.0, 3.0 );
    const float twinkle = 0.75 + 0.25 * sin( phase * 3.0 + CYB_hash13( star_cell + 3.1 ) * TAU );
    color += star * twinkle * float3( 0.45, 0.62, 1.0 ) * smoothstep( 0.04, 0.38, dir.z );

    fragColor = vec4( max( color, 0.0 ), 1.0 );
}

float3 CYB_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    CYB_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [11] Prism Vortex  (from prism_vortex.hlsl)
// =============================================================================
// Original rainbow spiral study inspired by Colors Embody (Peace).
// Visual reference: https://www.shadertoy.com/view/lffyWf
// Flat UV bake. No reference source or external texture copied.
float3 PRI_spectrum(float h) {
    float3 c = abs(fract(h + float3(0, 0.6666667, 0.3333333))*6.0 - 3.0);
    return saturate(c - 1.0);
}
float3 PRI_decodePalette(float3 c) {
    return float3(c.r<=0.04045?c.r/12.92:pow((c.r+0.055)/1.055,2.4),
                  c.g<=0.04045?c.g/12.92:pow((c.g+0.055)/1.055,2.4),
                  c.b<=0.04045?c.b/12.92:pow((c.b+0.055)/1.055,2.4));
}
void PRI_mainImage(out float4 fragColor, in float2 fragCoord) {
    float2 p = (fragCoord/iResolution.xy - 0.5)*2.2;
    float r = length(p);
    float phase = TAU*iLoop;
    float angle = atan2(p.y,p.x);
    float winding = angle + 7.0*sqrt(r+0.015) - phase;
    float ripple = 0.18*sin(5.0*angle + 16.0*r + phase);
    float ribbon = 0.5 + 0.5*sin(3.0*winding + ripple);
    float strands = 0.5 + 0.5*sin(15.0*winding + 2.5*sin(3.0*angle+phase));
    float mask = smoothstep(0.24,0.78,ribbon);
    float envelope = smoothstep(0.015,0.12,r)*(1.0-smoothstep(0.60,0.98,r));
    float hue = 1.3*r + 0.36*sin(3.0*winding) + 0.23*strands + 0.18*sin(phase);
    float3 color = PRI_spectrum(hue);
    color = lerp(color, float3(1,1,1), 0.5*pow(strands,12.0)*mask);
    color *= (0.10 + 0.90*mask)*(0.45+0.55*strands)*envelope;
    fragColor=float4(PRI_decodePalette(saturate(color)),1);
}

float3 PRI_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    PRI_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// [12] Rose Warp  (from rose_warp.hlsl)
// =============================================================================
// Original periodic domain-warp study, inspired by the visual style of
// "Base warp fBM" by trinketMage: https://www.shadertoy.com/view/tdG3Rd
// No source or input texture from the reference is embedded.
// Flat UV material bake (not a panorama). Both UV axes and time are periodic.
float ROS_roseHash(float2 p)
{
    p = mod(p, 4.0);
    return fract(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}
float ROS_roseNoise(float2 p)
{
    float2 cell = floor(p), f = fract(p);
    f = f*f*f*(f*(f*6.0-15.0)+10.0);
    return mix(mix(ROS_roseHash(cell), ROS_roseHash(cell+float2(1,0)), f.x),
               mix(ROS_roseHash(cell+float2(0,1)), ROS_roseHash(cell+float2(1,1)), f.x), f.y);
}
float ROS_roseFbm(float2 p)
{
    float result = 0.0, amp = 0.5;
    [unroll] for(int k=0; k<3; ++k) {
        result += amp * ROS_roseNoise(p);
        p = p*2.0 + float2(3,5);
        amp *= 0.5;
    }
    return result / 0.875;
}
void ROS_mainImage(out float4 fragColor, in float2 fragCoord)
{
    float2 uv = fragCoord / iResolution.xy;
    float phase = TAU * iLoop;
    float2 orbit = float2(cos(phase),sin(phase));
    float2 p = uv * 4.0;
    float2 q = float2(ROS_roseFbm(p + orbit*0.55),
                      ROS_roseFbm(p + float2(2.8,1.3) - orbit*0.55));
    float2 r = float2(ROS_roseFbm(p + 2.0*q + float2(1.7,4.2) + orbit*0.45),
                      ROS_roseFbm(p + 2.0*q + float2(5.1,0.8) - orbit.yx*0.45));
    float field = ROS_roseFbm(p + 2.8*r);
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

float3 ROS_EvaluateSky(float3 direction, float time)
{
    float2 fc = SR_Begin(direction, time, 4.0000 * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    ROS_mainImage(color, fc);
    return max(color.rgb, 0.0);
}

// =============================================================================
// Dispatcher: slider "Sky" escolhe o ceu; 1 = brilho, 2 = duracao do ciclo.
// =============================================================================
float3 EvaluateSky(float3 direction, float time)
{
    int sky = (int)round(Param(0));
    float gain = SR_Slider(1, 0.0, 1.0, 4.0);
    [branch] if (sky == 0) return STO_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 1) return BOR_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 2) return GAR_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 3) return PVX_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 4) return AVX_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 5) return SHA_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 6) return SIN_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 7) return NEB_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 8) return VTX_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 9) return BHO_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 10) return CYB_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 11) return PRI_EvaluateSky(direction, time) * gain;
    [branch] if (sky == 12) return ROS_EvaluateSky(direction, time) * gain;
    return 0.0;
}
