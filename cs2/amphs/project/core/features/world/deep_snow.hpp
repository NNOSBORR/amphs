#pragma once
#include <cstdint>
#include <d3d11.h>

// World > weather > "deep snow" (2026-10-11): neve com VOLUME, igual mapa de
// workshop nevado (carro enterrado, montes fofos no topo do muro, beirada que
// cai pela quina, acumulo no pe da parede). Referencia: clipe TikTok do
// usuario (Mirage nevada).
//
// O que ja existia so pinta: snow cover troca o material do chao
// (surface_weather) e object snow pinta o topo dos props na tela. Nada disso
// muda a SILHUETA. Aqui a neve e' uma malha 3D de verdade:
//
//   jogo (on_frame_stage, stage 7): traces verticais numa grade de 8 u em tiles
//     de 512 u em volta da camera (primeiro hit de cima = onde a neve cai; sob
//     telhado nao tem). Campo de altura -> espessura por lugar (fina no chao
//     andavel, grossa em cima de carro/muro/telhado, monte no pe da parede) ->
//     fechamento + suavizacao (montes arredondados) -> malha por amostra com
//     beirada arredondada na quina (posicao exata da quina por trace
//     horizontal). Tudo com orcamento de tempo por frame.
//   render (draw, chamado pelo pass do meio do frame do postfx_depth): sobe as
//     malhas prontas pra GPU e desenha no RT HDR da cena com o DSV da cena
//     (depth test + escrita), antes dos translucidos: fumaca, molotov e
//     particulas ficam certas por cima. Neve fina usa alpha-to-coverage.
//
// Visual apenas: colisao/movimento continuam no chao original. Espessura no
// chao andavel e' limitada (pe/arma no chao nao somem).
namespace features::world::deep_snow {

	// Qualquer thread: so leitura de settings.
	[[nodiscard]] bool enabled( );

	// Thread do jogo (frame stage 7, em jogo): gera/atualiza tiles.
	void on_frame_stage( );

	// Teardown do mapa: tudo some (malhas da GPU soltas no proximo draw).
	void on_level_shutdown( );

	// Menu: aplica um nivel (0 dusting .. 4 blizzard) nos sliders da neve
	// funda + neve caindo (particulas), vento e nevoa. 5 = custom (nada).
	void apply_level( int level );

	// Contexto do pass do meio do frame (postfx_depth::run_object_snow).
	struct draw_ctx
	{
		ID3D11DeviceContext* context{};
		ID3D11Device* device{};
		ID3D11RenderTargetView* rtv{};          // RT da cena (HDR, MSAA)
		ID3D11DepthStencilView* dsv{};          // DSV da cena (escrita)
		UINT width{}, height{};
		double m[ 4 ][ 4 ]{};                   // mundo -> clip (linhas 0,1,3 usadas)
		double depth_a{}, depth_b{};            // d = a + b / w (faixa do viewport ja embutida)
		bool reversed{};
		float eye[ 3 ]{};
		ID3D11ShaderResourceView* scene_srv{};  // cor da cena resolvida ate aqui (t0)
		ID3D11ShaderResourceView* lin_srv{};    // profundidade linear (t4)
		ID3D11ShaderResourceView* exposure_srv{};   // log(exposicao) suavizada, 1x1 (t2); nullptr = calcula na hora
		ID3D11Buffer* depth_cb{};               // DepthCB (b1)
		ID3D11SamplerState* smp_linear{};
		ID3D11SamplerState* smp_point{};
		float time{};
	};

	// Render thread: estado de OM/RS/shaders/SRV/CB do pixel shader salvo e
	// restaurado por quem chama; IA (VB/IB) e CB do VS sao salvos aqui.
	// Retorna false se nao desenhou nada.
	bool draw( const draw_ctx& ctx );

	// Render thread: device morrendo / shutdown da DLL.
	void release_gpu( );

	// Render thread (fim do Present): desligado = solta as malhas da GPU e
	// esvazia a fila (o draw nao roda mais pra fazer isso).
	void trim( );

	// ── mapa de teto (10-11) ──
	// Os mesmos traces verticais viram uma textura R32F 2048x2048 de 8 u/texel
	// (endereco = amostra global & 2047): altura do PRIMEIRO hit de cima.
	// Pixel com z >= teto - 6 = ao ar livre. Substitui o teste de ceu em tela
	// do object snow (subia em tela procurando o teto; teto fora da tela =
	// "aberto" => neve dentro do mercado da Mirage, piscando com a camera).
	constexpr float k_sky_unknown = 3.0e38f;    // ainda nao tracado
	constexpr float k_sky_open = -3.0e38f;      // nada em cima (buraco/fora do mapa)

	// Render thread (Present): o object snow quer o mapa (liga os traces
	// mesmo com a neve funda desligada).
	void set_sky_map_wanted( bool wanted );

	// Render thread: aplica os blocos pendentes e devolve o SRV (nullptr = sem mapa).
	[[nodiscard]] ID3D11ShaderResourceView* sky_map( ID3D11Device* device, ID3D11DeviceContext* context );

} // namespace features::world::deep_snow
