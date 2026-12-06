#pragma once

#include <bit>
#include <cstdint>
#include <string_view>

#include <core/features/features.hpp> // g_econ_item_system
#include <core/features/changer/sticker_markup_table.hpp>

// ─── referencia de posicao do adesivo (StickerMarkup do modelo) ──────────────
// O jogo nao guarda a posicao do adesivo em coordenada absoluta: o par
// "offset x/y" e RELATIVO a uma marcacao do modelo da arma (bloco StickerMarkup
// do .vmdl, campo Index), e quem diz qual marcacao e o atributo
// "sticker slot N schema". Sem o atributo, vale o proprio numero do slot.
//
// RE do client.dll (2026-11-11, IDB de 10-17):
//  - montador da lista de adesivos do material (sub_180788E00): schema != -1
//    ? schema : slot  ->  busca a marcacao (sub_18078D460: Index == n E
//    LegacyModel == malha em uso). Nao achou = entrada ZERADA (offset 0,
//    escala 0): o adesivo sai num ponto qualquer do UV.
//  - ferramenta de aplicar (sub_180E6FE50, roda todo frame no painel): a global
//    "slot" (patterns::sticker_tool_slot) e esse MESMO Index. Marcacao nao
//    achada = retorna sem publicar offset: o arraste nao faz nada.
//
// As marcacoes mudam por arma E por malha (kit legacy usa body_legacy): a AK so
// tem 0..3 nas duas; a Deagle tem 0..4 na nova e 0..3 na antiga. Mandar
// schema = slot (como era) quebrava o 5o slot em 17 armas na malha nova e 13 na
// antiga. Aqui o slot sem marcacao propria cai na primeira marcacao viva.
//
// Tabela gerada: tools/sticker_markup/gen_table.py (rodar se um update do CS2
// mexer em modelo de arma).
namespace features::changer::sticker_markup {

	namespace detail {

		[[nodiscard]] constexpr char lower( char c )
		{
			return c >= 'A' && c <= 'Z' ? static_cast< char >( c - 'A' + 'a' ) : c;
		}

		[[nodiscard]] constexpr bool same_name( std::string_view a, std::string_view b )
		{
			if ( a.size( ) != b.size( ) ) return false;
			for ( std::size_t i{}; i < a.size( ); ++i )
			{
				if ( lower( a[ i ] ) != lower( b[ i ] ) ) return false;
			}
			return true;
		}

		// "weapons/models/deagle/weapon_pist_deagle.vmdl" -> "weapon_pist_deagle"
		[[nodiscard]] constexpr std::string_view base_name( std::string_view model_player )
		{
			if ( const auto cut = model_player.find_last_of( "/\\" ); cut != std::string_view::npos ) model_player.remove_prefix( cut + 1 );
			if ( const auto dot = model_player.find( '.' ); dot != std::string_view::npos ) model_player = model_player.substr( 0, dot );
			if ( model_player.size( ) > 4 && same_name( model_player.substr( model_player.size( ) - 4 ), "_ag2" ) ) model_player.remove_suffix( 4 );
			return model_player;
		}

	} // namespace detail

	// Index do StickerMarkup a que os offsets do slot (0..4) se referem.
	// Arma fora da tabela ou malha sem marcacao: o proprio slot (comportamento antigo).
	[[nodiscard]] constexpr int reference_index( std::string_view model_player, bool legacy, int slot )
	{
		if ( slot < 0 || slot > 7 ) return slot;

		const auto base = detail::base_name( model_player );
		for ( const auto& row : detail::k_rows )
		{
			if ( !detail::same_name( row.model, base ) ) continue;

			const auto all = static_cast< unsigned >( legacy ? row.legacy : row.hd );
			if ( !all || ( all >> slot & 1u ) ) return slot;

			const auto live = all & ~static_cast< unsigned >( legacy ? row.legacy_deprecated : row.hd_deprecated );
			return std::countr_zero( live ? live : all );
		}
		return slot;
	}

	[[nodiscard]] inline int reference_index( std::int16_t def, int paint_kit, int slot )
	{
		const auto* item = g_econ_item_system.find_def( def );
		if ( !item ) return slot;

		const auto* kit = paint_kit > 0 ? g_econ_item_system.find_paint_kit( paint_kit ) : nullptr;
		return reference_index( item->model_player, kit && kit->legacy_model, slot );
	}

	// conferencias de compilacao contra a tabela gerada
	static_assert( reference_index( "weapons/models/deagle/weapon_pist_deagle.vmdl", false, 4 ) == 4 );
	static_assert( reference_index( "weapons/models/deagle/weapon_pist_deagle.vmdl", true, 4 ) == 0 );
	static_assert( reference_index( "weapons/models/deagle/weapon_pist_deagle_ag2.vmdl", true, 3 ) == 3 );
	static_assert( reference_index( "weapons/models/ak47/weapon_rif_ak47.vmdl", false, 4 ) == 0 );
	static_assert( reference_index( "weapons/models/knife/whatever.vmdl", false, 4 ) == 4 );

} // namespace features::changer::sticker_markup
