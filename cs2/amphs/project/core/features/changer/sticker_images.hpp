#pragma once

// Adesivo com imagem do usuario (2026-11-11).
//
// A imagem (PNG/JPG/BMP em %APPDATA%\amphs.club\stickers) vira um "kit" LOCAL:
// id em [k_first_id, k_last_id], calculado do nome do arquivo. Esse id vive no
// config como qualquer sticker (applied_sticker::kit) mas nunca chega no jogo
// nem no sync: quem escreve o atributo (cosmetics.cpp, collect) troca pelo id
// do adesivo PORTADOR via resolve_kit().
//
// Portador = adesivo de papel antigo do jogo (capsules de 2014) cuja arte e
// uma unica textura BC7 1024. O material da arma le essa textura pelo handle,
// entao a troca e a do bomb code: o binding STOCK do portador passa a apontar
// pro data da nossa copia (vtex_c gerado em csgo/materials/amphs_stk/). E
// global: todo adesivo daquele kit na tela mostra a imagem — por isso cada
// imagem em uso ganha um portador proprio.
//
// Threads: biblioteca (refresh/list/import/remove/thumbnail) = thread do menu;
// resolve_kit = qualquer thread (so atomics); on_game_frame/release/shutdown =
// thread do jogo; a geracao da textura roda num worker.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <core/features/changer/changer.hpp>
#include <core/settings.hpp>

namespace features::changer::sticker_images {
	constexpr int k_first_id{ settings::changer::applied_sticker::k_custom_first };
	constexpr int k_last_id{ settings::changer::applied_sticker::k_custom_last };
	// chave de imagem do kit local ("amphs_stk:<id>:<carimbo>"), reconhecida pelo
	// econ_item_system::get_skin_image
	constexpr std::string_view k_image_prefix{ "amphs_stk:" };

	[[nodiscard]] constexpr bool is_custom( int kit ) { return kit >= k_first_id && kit <= k_last_id; }

	struct image_info
	{
		int id{};
		std::string name{}; // nome do arquivo sem extensao (UTF-8)
	};

	// ── biblioteca ───────────────────────────────────────────────────────────
	// Relê a pasta (no maximo 1x por segundo; force = agora).
	void refresh( bool force = false );
	[[nodiscard]] std::vector<image_info> list( );
	// Kit local da imagem (ponteiro estavel). nullptr = id desconhecido ou
	// arquivo que sumiu da pasta.
	[[nodiscard]] const econ_item_system::sticker_kit* find_kit( int id );
	// Miniatura pro menu (so thread de render). nullptr = carregando/falhou.
	[[nodiscard]] const econ_item_system::skin_image* thumbnail( int id );
	[[nodiscard]] const econ_item_system::skin_image* thumbnail( std::string_view image_key );
	// Seletor de arquivo do Windows (thread propria); copia os escolhidos pra pasta.
	void import_dialog( );
	[[nodiscard]] bool import_busy( );
	void open_folder( );
	bool remove( int id );
	// Linha de rodape da aba ("3 images", "Could not copy ...").
	[[nodiscard]] std::string library_status( );
	// Caminho e carimbo (tamanho/mtime) do arquivo; false = sumiu.
	[[nodiscard]] bool locate( int id, std::wstring& path, std::uint64_t& stamp );

	// ── jogo ─────────────────────────────────────────────────────────────────
	// Kit que vai pro atributo "sticker slot N id": o proprio pra adesivo do
	// jogo; pra imagem, o portador ja trocado, ou 0 enquanto nao esta pronto
	// (o slot fica de fora e entra quando generation() mudar).
	[[nodiscard]] int resolve_kit( int kit );
	// Sobe quando um portador fica pronto/troca/solta: armas e preview com
	// adesivo de imagem reaplicam.
	[[nodiscard]] std::uint32_t generation( );
	// "Preparing...", "Applied", ou o erro (pro menu).
	[[nodiscard]] std::string status( int id );
	void on_game_frame( );
	void release( );  // level shutdown
	void shutdown( ); // unload

} // namespace features::changer::sticker_images
