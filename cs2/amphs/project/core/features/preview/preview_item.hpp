#pragma once

#include <cstdint>
#include <string>

#include <core/features/preview/preview.hpp>

// ─── item nativo do preview ──────────────────────────────────────────────────
// Serializa o request num CEconItemPreviewDataBlock e chama o CreateTempPreviewItem
// do jogo. O item id resultante e o que o painel Panorama consome.
//
// Valve mantem um numero PEQUENO de slots temporarios rotativos. Por isso o
// resultado fica "travado" (result_locked) ate o painel que o usa ser aposentado:
// soltar cedo demais faz o proximo item reciclar o slot que a cena antiga ainda
// referencia, e o preview pisca a arma errada.
namespace features::preview::item {

	struct result
	{
		std::uint64_t item_id{};
		std::uint16_t def_index{};
		std::string model_path{};
		bool custom_model{};
		status model_status{ status::ready };
		bool counter_terrorist{};
		bool loadout_player{};
		int paint_kit{};
		std::uint64_t revision{};
		bool complex_cosmetics{};
		presentation mode{ presentation::weapon };

		bool valid{};
		bool current{};
	};

	bool initialize( );
	void shutdown( );

	// thread de UI/render: so serializa e copia, nao toca no econ do jogo.
	void request( const preview::request& req );

	// thread do jogo
	void process_pending( );
	void release_for_next_request( );

	[[nodiscard]] bool is_result_locked( );
	[[nodiscard]] std::uint64_t latest_revision( );
	[[nodiscard]] result get_result( );
	// Returns a copy keyed by the temporary item's ID, including custom-colors OFF.
	[[nodiscard]] bool color_override( std::uint64_t item_id, settings::changer::applied_skin& skin );

} // namespace features::preview::item
