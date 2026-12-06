#pragma once
#include <core/settings.hpp>

// Lista de materiais de chams exibida no menu (nome -> id). Compartilhada entre
// a aba de players (combo de material) e o Options da luva no inventario.
// Only the base materials are exposed; occluded layers pick the ignorez twin
// automatically at apply time (settings::esp::to_occluded_cham). The amphs
// additions live at the end of the enum (config compat), so the combo maps
// display index -> id through a table instead of casting the index.
namespace rendering::chams_list {

	inline constexpr const char* k_names[ ]{
			"flat", "metallic", "matte", "bloom", "outlines", "glow", "electric", "distortion", "hologram", "pearl",
			"shaded", "iridescent", "latex", "fresnel glow", "glass", "chrome", "crystal", "flow", "dark matter", "data", "purple glow", "metallic 2", "liquid", "weed", "prism vortex (test)", "wireframe", "ghost", "ghost hp"
		};
	inline constexpr settings::esp::cham_ids k_ids[ ]{
			settings::esp::cham_ids::flat, settings::esp::cham_ids::metallic, settings::esp::cham_ids::matte,
			settings::esp::cham_ids::bloom, settings::esp::cham_ids::outlines,
			settings::esp::cham_ids::glow, settings::esp::cham_ids::electric, settings::esp::cham_ids::distortion,
			settings::esp::cham_ids::hologram, settings::esp::cham_ids::pearl,
			settings::esp::cham_ids::shaded, settings::esp::cham_ids::iridescent, settings::esp::cham_ids::latex,
			settings::esp::cham_ids::fresnel_glow, settings::esp::cham_ids::glass, settings::esp::cham_ids::chrome,
			settings::esp::cham_ids::crystal, settings::esp::cham_ids::flow, settings::esp::cham_ids::dark_matter,
			settings::esp::cham_ids::data, settings::esp::cham_ids::purple_glow, settings::esp::cham_ids::metallic2,
			settings::esp::cham_ids::liquid, settings::esp::cham_ids::weed, settings::esp::cham_ids::prism_vortex, settings::esp::cham_ids::wireframe, settings::esp::cham_ids::ghost, settings::esp::cham_ids::ghost_hp
		};
	static_assert( std::size( k_names ) == std::size( k_ids ) );
	inline constexpr int k_count = static_cast< int >( std::size( k_names ) );

	// nome do material pro valor exibido na linha; preset/animado = "custom"
	[[nodiscard]] inline const char* name_of( settings::esp::cham_ids id )
	{
		const auto visible = settings::esp::to_visible_cham( id );
		for ( auto i = 0; i < k_count; ++i )
		{
			if ( k_ids[ i ] == visible ) return k_names[ i ];
		}
		return "custom";
	}
}
