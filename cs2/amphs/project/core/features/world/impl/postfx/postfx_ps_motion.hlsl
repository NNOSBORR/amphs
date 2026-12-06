// Short temporal exposure. CPU supplies a frame-time-correct history weight.
// So o mundo borra: HUD e viewmodel (mascara 0 agora OU no frame do history)
// saem com a cor atual, entao nem a mao nem a HUD deixam rastro.
Texture2D    tex_current   : register( t0 );
Texture2D    tex_history   : register( t1 );
Texture2D    tex_mask      : register( t2 );  // mundo deste frame
Texture2D    tex_mask_prev : register( t3 );  // mundo do frame guardado no history
SamplerState smp           : register( s0 );

cbuffer PostCB : register( b0 )
{
    float amount;
    float k;        // exp(-frame_seconds / persistence_seconds)
    float texel_x;
    float texel_y;
};

float4 main( float4 pos : SV_POSITION, float2 uv : TEXCOORD0 ) : SV_Target
{
    float4 c = tex_current.Sample( smp, uv );
    float4 h = tex_history.Sample( smp, uv );
    float world = tex_mask.Sample( smp, uv ).r * tex_mask_prev.Sample( smp, uv ).r;
    return float4( lerp( c.rgb, h.rgb, k * world ), c.a );
}
