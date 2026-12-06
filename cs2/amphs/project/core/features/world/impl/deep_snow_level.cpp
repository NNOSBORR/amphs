#include <pch/pch.hpp>
#include <core/settings.hpp>
#include "../deep_snow.hpp"
#include "../weather_types.hpp"

// Niveis da neve funda (menu: world > weather > deep snow > level). Separado do
// deep_snow.cpp porque so mexe em settings: entra tambem no alvo do preview.
namespace features::world::deep_snow {

	namespace {

		bool g_wind_by_level{}, g_fog_by_level{};

		void set_flag( xui::setting& s, bool v )
		{
			s.value = v;
			s.armed = v;
			s.bind.active = v;
		}

	} // namespace

	void apply_level( int level )
	{
		if ( level < 0 || level > 4 ) return;
		auto& w = settings::g_world.m_weather;
		//                              dusting light moderate heavy blizzard
		constexpr float depth[ 5 ]    { 1.5f,  4.0f,  8.0f,  13.0f, 18.0f };
		constexpr float ground[ 5 ]   { 0.4f,  1.0f,  1.5f,  2.0f,  2.5f };
		constexpr float drifts[ 5 ]   { 0.0f,  0.3f,  0.6f,  0.85f, 1.0f };
		constexpr float soft[ 5 ]     { 0.3f,  0.45f, 0.6f,  0.75f, 0.9f };
		constexpr float cover[ 5 ]    { 0.3f,  0.5f,  0.7f,  0.85f, 0.95f };
		constexpr float quantity[ 5 ] { 45.0f, 90.0f, 160.0f, 240.0f, 320.0f };
		constexpr float speed[ 5 ]    { 0.7f,  0.9f,  1.1f,  1.6f,  2.3f };
		constexpr float size[ 5 ]     { 0.8f,  0.9f,  1.0f,  1.1f,  1.15f };

		set_flag( w.deep_snow, true );
		w.deep_snow_depth.value = depth[ level ];
		w.deep_snow_ground.value = ground[ level ];
		w.deep_snow_drifts.value = drifts[ level ];
		w.deep_snow_softness.value = soft[ level ];

		// Chao + topo dos props (material/tela) junto: sem buraco onde a malha nao chega.
		set_flag( w.snow_cover, true );
		w.snow_cover_amount.value = cover[ level ];
		set_flag( w.snow_on_objects, level >= 1 );

		// Neve caindo.
		w.migrate_selection( );
		w.migrate_controls( );
		const auto index = world_weather::index( world_weather::type::snow );
		if ( index >= 0 )
		{
			auto& e = w.per_effect[ static_cast< std::size_t >( index ) ];
			set_flag( w.enabled, true );
			w.effects.values[ index ] = true;
			e.quantity.value = quantity[ level ];
			e.speed.value = speed[ level ];
			e.size.value = size[ level ];
		}

		// Vento e nevoa so nos fortes; nos fracos desliga so o que o nivel ligou.
		if ( level >= 3 )
		{
			set_flag( w.wind, true );
			w.wind_strength.value = level == 4 ? 5.0f : 2.5f;
			w.wind_turbulence.value = level == 4 ? 3.0f : 1.5f;
			g_wind_by_level = true;
			set_flag( w.fog_enabled, true );
			w.fog_density.value = level == 4 ? 0.8f : 0.35f;
			w.fog_anisotropy.value = 0.15f;
			w.fog_draw_distance.value = level == 4 ? 2800.0f : 6000.0f;
			w.fog_color.value = xdraw::color{ 215, 225, 240, 255 };
			g_fog_by_level = true;
		}
		else
		{
			if ( g_wind_by_level ) { set_flag( w.wind, false ); g_wind_by_level = false; }
			if ( g_fog_by_level ) { set_flag( w.fog_enabled, false ); g_fog_by_level = false; }
		}
	}

} // namespace features::world::deep_snow
