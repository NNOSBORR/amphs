// xdraw - vidro liquido (pixel shader do draw_list::rect_filled_blurred).
//
// Implementacao propria do amphs. A tecnica (SDF de retangulo arredondado,
// perfil de lente na borda, separacao cromatica ao longo da normal, luz de
// borda direcional) foi estudada no demo publico liquidDX11 (codigo do app sob
// licenca MIT) - ver THIRD-PARTY-NOTICES.md na raiz de cs2/amphs. Nenhum trecho
// de codigo foi copiado de la.
//
// Gerar o .inc (rodar nesta pasta):
//   fxc /nologo /T ps_4_0 /E main /O3 /Fh glass_ps.inc /Vn glass_ps_bytecode glass_ps.hlsl
//
// O miolo do retangulo sai IGUAL ao caminho antigo (1 amostra do blur * cor do
// vertice, com a tinta dobrada por cima); a lente so existe na faixa da borda.

Texture2D tex_blur : register( t0 );	// cena desfocada (cadeia do blur, meia resolucao)
Texture2D tex_scene : register( t1 );	// cena nitida (copia do backbuffer que alimentou o blur)
SamplerState samp : register( s0 );

cbuffer glass_cb : register( b0 )
{
	float4 g_rect;	// xy = centro, zw = meia-extensao (px de tela, ja escalados)
	float4 g_radii;	// raio por canto: tl, tr, br, bl (px)
	float4 g_ink;	// tinta do vidro dobrada no shader (rgb, a) - a = 0: sem tinta
	float4 g_view;	// xy = 1/viewport, z = 1/alfa do tint na emissao, w = raio do campo da lente (px)
	float4 g_lens;	// x = refracao (px, + amostra pra fora), y = largura da faixa (px), z = chroma (px), w = nitidez na faixa
	float4 g_edge;	// x = intensidade do filete, y = largura do filete (px), z = sombra interna, w = afinar a tinta na borda
	float4 g_light;	// xy = direcao PARA a luz (unitaria, y pra baixo), z = reflexo do lado oposto, w = brilho difuso da faixa
	float4 g_fx;	// brilho do cursor: xy = posicao (px de tela), z = forca (0 = desligado), w = 1/raio^2
};

struct ps_in
{
	float4 pos : SV_POSITION;
	float2 uv : TEXCOORD0;
	float4 col : COLOR0;
};

float4 main( ps_in i ) : SV_Target
{
	const float2 p = i.pos.xy - g_rect.xy;
	const float2 hs = g_rect.zw;
	const float2 sgn = float2( p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0 );
	const float2 ap = abs( p );

	// forma real (raio por canto): e nela que o filete de luz se apoia
	const float2 rs = p.x > 0.0 ? g_radii.yz : g_radii.xw;
	const float rr = p.y > 0.0 ? rs.y : rs.x;
	const float2 q = ap - hs + rr;
	const float d = min( max( q.x, q.y ), 0.0 ) + length( max( q, 0.0 ) ) - rr;

	// campo da lente: o mesmo retangulo com raio >= faixa. Assim a normal e
	// continua em toda a faixa (canto vivo nao vira emenda de moldura).
	const float rl = g_view.w;
	const float2 ql = ap - hs + rl;
	const float2 qm = max( ql, 0.0 );
	const float lm = length( qm );
	const float dl = min( max( ql.x, ql.y ), 0.0 ) + lm - rl;
	float2 n = ql.x > ql.y ? float2( sgn.x, 0.0 ) : float2( 0.0, sgn.y );
	if ( lm > 0.0001 )
	{
		n = sgn * qm / lm;
	}

	// 0 no miolo -> 1 na borda; perfil de quarto de circulo: quase nada ate o
	// meio da faixa e forte so nos ultimos pixels (borda de vidro grosso)
	const float t = saturate( 1.0 + dl / g_lens.y );
	const float lens = 1.0 - sqrt( saturate( 1.0 - t * t ) );

	float4 bg;
	if ( t > 0.0 )
	{
		const float2 off = n * ( lens * g_lens.x ) * g_view.xy;
		const float2 chr = n * ( lens * g_lens.z ) * g_view.xy;
		const float2 uv_g = i.uv + off;

		const float4 mid = tex_blur.SampleLevel( samp, uv_g, 0.0 );
		bg = float4( tex_blur.SampleLevel( samp, uv_g + chr, 0.0 ).r, mid.g, tex_blur.SampleLevel( samp, uv_g - chr, 0.0 ).b, mid.a );

		const float k = g_lens.w * t * t;
		if ( k > 0.001 )
		{
			const float3 sharp = float3(
				tex_scene.SampleLevel( samp, uv_g + chr, 0.0 ).r,
				tex_scene.SampleLevel( samp, uv_g, 0.0 ).g,
				tex_scene.SampleLevel( samp, uv_g - chr, 0.0 ).b );
			bg.rgb = lerp( bg.rgb, sharp, k );
		}
	}
	else
	{
		bg = tex_blur.SampleLevel( samp, i.uv, 0.0 );
	}

	// vidro + tinta = o mesmo resultado de desenhar o blur e depois a tinta por
	// cima (dois blends), num so. f = quanto do alfa original sobrou no pixel
	// (fade de abrir/fechar, fade da rolagem, serrilhado da borda).
	const float f = saturate( i.col.a * g_view.z );
	const float a_glass = bg.a * i.col.a;
	const float a_ink = g_ink.a * f * ( 1.0 - g_edge.w * lens );
	const float a_out = a_glass + a_ink - a_glass * a_ink;
	float3 rgb = ( bg.rgb * i.col.rgb * ( a_glass * ( 1.0 - a_ink ) ) + g_ink.rgb * a_ink ) / max( a_out, 0.0001 );

	// luz: mais forte de onde ela vem (topo-esquerda), reflexo fraco do outro
	// lado. `along` faz o brilho cair ao longo da borda reta (canto da luz mais
	// aceso, ponta oposta mais apagada) em vez de uma linha uniforme.
	const float l = dot( n, g_light.xy );
	const float front = saturate( l );
	const float back = saturate( -l );
	const float along = dot( p / max( hs, 1.0 ), g_light.xy ) * 0.36;
	const float lit = front * sqrt( front ) * lerp( 0.4, 1.0, saturate( 0.5 + along ) )
		+ back * sqrt( back ) * g_light.z * lerp( 0.4, 1.0, saturate( 0.5 - along ) );

	// sombra interna: do lado que nao pega luz, sumindo pra dentro da faixa
	rgb *= 1.0 - g_edge.z * t * t * ( 1.0 - front );

	// brilho difuso da faixa + filete especular fino colado na borda
	float rim = saturate( 1.0 + d / g_edge.y );
	rim *= rim;
	rgb += g_edge.x * ( rim * ( 0.14 + lit ) + g_light.w * t * t * lit );

	// brilho que acompanha o mouse (g_fx.z = 0: desligado): mancha suave no
	// vidro, mais forte no filete da borda perto do cursor
	if ( g_fx.z > 0.001 )
	{
		const float2 dc = i.pos.xy - g_fx.xy;
		const float glow = g_fx.z * exp( -dot( dc, dc ) * g_fx.w );
		rgb += glow * ( 0.045 + 0.10 * t * t + 0.55 * rim );
	}

	return float4( rgb, a_out );
}
