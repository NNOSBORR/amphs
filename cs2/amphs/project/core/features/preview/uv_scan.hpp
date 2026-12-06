#pragma once

// ─── leitura da superficie da arma do preview (pixel -> textura) ─────────────
// Pra pintar direto na arma 3D do preview (paint_editor.hpp) e preciso saber, pra
// cada pixel da imagem do painel, em que ponto da textura da skin ele cai. O
// jogo nao expoe isso; aqui ele e MEDIDO:
//
//  1. por ~meio segundo a arma do preview (features::preview::preview_weapon_entity)
//     e desenhada com materiais nossos sem luz (csgo_unlitgeneric) em vez da skin:
//     um branco, um preto e 18 de listras (9 bits de u + 9 bits de v em codigo de
//     Gray). Quem troca o material e o hook de generate_primitives
//     (esp/item/item.chams.cpp), lendo hook_material( );
//  2. a cada padrao a imagem do painel e lida de volta (read_frame_pixels) e cada
//     pixel decide o bit dele comparando com o proprio branco/preto — luz,
//     tonemap e cor do fundo nao importam. O canal azul leva a paridade do
//     padrao: e o que garante que o frame lido ja e o do padrao pedido;
//  3. bits finos demais pra resolucao da tela saem cinza (mip) e param a leitura
//     daquele pixel: o ponto fica no centro da celula que deu pra resolver.
//
// O resultado vale pra uma VISTA (rotacao + tamanho): girou a arma, le de novo.
// Enquanto le, quem desenha o preview mostra uma copia congelada (snapshot_frame).
//
// So funciona 1:1 em kit cujo pattern usa o UV da malha sem transformacao
// (custom paint job); patina/gunsmith com escala/offset por seed saem deslocados.

#include <cstdint>

namespace features::preview::uv_scan {

	enum class state : int { off, preparing, scanning, ready, failed };

	constexpr int k_bits{ 9 };                  // 512 celulas por eixo
	constexpr std::uint16_t k_none{ 0xFFFF };   // pixel sem arma

	// Mapa pixel do frame -> textura. u/v em 0..65534 = 0..1, k_none = nada ali.
	// Os ponteiros valem ate o proximo tick( ).
	struct surface
	{
		int w{}, h{};
		const std::uint16_t* u{};
		const std::uint16_t* v{};
	};

	// ── menu (thread de render) ─────────────────────────────────────────────
	// Todo frame enquanto a pintura 3D esta aberta (e uma vez com wanted = false
	// ao fechar). view_key identifica a vista: mudou = le de novo.
	void tick( bool wanted, std::uint64_t view_key );
	[[nodiscard]] state current( );
	[[nodiscard]] float progress( );             // 0..1 durante scanning
	[[nodiscard]] const char* error( );          // texto curto quando failed
	[[nodiscard]] bool get( surface& out );      // true so com state::ready

	// ── jogo ────────────────────────────────────────────────────────────────
	// frame stage: gera as texturas (worker) e cria os materiais.
	void on_game_frame( );
	// material criado pelo engine morre com o mapa.
	void level_shutdown( );
	// generate_primitives: material pra arma do preview AGORA; 0 = nao mexe.
	[[nodiscard]] std::uintptr_t hook_material( );

} // namespace features::preview::uv_scan
