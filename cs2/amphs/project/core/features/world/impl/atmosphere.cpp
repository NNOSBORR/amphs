#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <cctype>
#include <functional>

#include "../atmosphere.hpp"

namespace features::world::atmosphere {

	namespace {

		// Snapshot do estado de antes do primeiro preset da sessao. Cada campo
		// entra uma vez so (chave = endereco); restaurar = rodar os lambdas.
		// Nunca copia xui::setting (o ctor registra `this`): guarda os 3 bools.
		struct saved
		{
			const void* key{};
			std::function<void( )> restore;
		};
		std::vector<saved> g_snapshot{};
		bool g_has_snapshot{};
		int g_applied{ -1 };

		[[nodiscard]] bool recorded( const void* key )
		{
			return std::ranges::any_of( g_snapshot, [ key ]( const saved& s ) { return s.key == key; } );
		}

		void on( xui::setting& s, bool enabled )
		{
			if ( !recorded( &s ) )
			{
				g_snapshot.push_back( { &s, [ p = &s, v = s.value, a = s.armed, b = s.bind.active ]( ) {
					p->value = v;
					p->armed = a;
					p->bind.active = b;
				} } );
			}
			// igual ao clique do checkbox (mesma escrita do preset do sky objects)
			s.value = enabled;
			s.armed = enabled;
			s.bind.active = enabled;
		}

		template <typename T>
		void raw( T& field, T value )
		{
			if ( !recorded( &field ) )
			{
				g_snapshot.push_back( { &field, [ p = &field, v = field ]( ) { *p = v; } } );
			}
			field = value;
		}

		template <typename T>
		void set( config::val<T>& field, T value ) { raw( field.value, value ); }
		void set( config::col& field, xdraw::color value ) { raw( field.value, value ); }

		void restore( )
		{
			// De tras pra frente: se algo entrou duas vezes por engano, o valor
			// mais antigo e o ultimo a ser escrito.
			for ( auto it = g_snapshot.rbegin( ); it != g_snapshot.rend( ); ++it )
			{
				it->restore( );
			}
			g_snapshot.clear( );
			g_has_snapshot = false;
		}

		[[nodiscard]] xdraw::color rgb( int r, int g, int b, int a = 255 )
		{
			return xdraw::color{ static_cast<std::uint8_t>( r ), static_cast<std::uint8_t>( g ),
				static_cast<std::uint8_t>( b ), static_cast<std::uint8_t>( a ) };
		}

		// ── base neutra: tudo que algum preset liga volta desligado ─────────
		void neutral( )
		{
			auto& sc = settings::g_world.m_scene;
			auto& sky = sc.skybox;
			auto& w = settings::g_world.m_weather;

			on( sky.custom_skybox, false );
			on( sky.animated_skybox, false );
			on( sky.shader_sky, false );
			on( sky.sky_chams, false );
			on( sky.custom_color, false );

			on( sc.lighting, false );
			on( sc.sun_direction, false );
			on( sc.world_setting, false );
			on( sc.world_chams, false );
			on( sc.bloom, false );
			set( sc.time_of_day, 0 );
			on( sc.exposure, false );
			on( sc.night_lights, false );

			on( sc.motion_blur, false );
			on( sc.god_rays, false );
			on( sc.chromatic_aberration, false );
			on( sc.nvg, false );
			on( sc.thermal, false );
			on( sc.crt, false );
			on( sc.psychedelic, false );
			on( sc.color_grading, false );
			on( sc.film_grain, false );
			on( sc.vignette, false );

			w.migrate_selection( );
			w.migrate_controls( );
			on( w.enabled, false );
			for ( auto& selected : w.effects.values ) raw( selected, false );
			on( w.lightning, false );
			on( w.fog_enabled, false );
			on( w.wetness, false );
			on( w.frost, false );
			on( w.rain_droplets, false );
			on( w.rain_fx, false );
			on( w.rain_sound, false );
			on( w.thunder_sound, false );
			on( w.snow_cover, false );
			on( w.snow_cover_auto, false );
			on( w.snow_on_objects, false );
			on( w.deep_snow, false );
			on( w.puddles, false );
			on( w.puddles_auto, false );
			on( w.wind, false );
		}

		// ── helpers de preset ──────────────────────────────────────────────

		// Indice do ceu da lista cujo caminho contem `key`; -1 = nenhum.
		[[nodiscard]] int find_sky( const char* key )
		{
			const auto& list = g_scene.get_skyboxes( );
			for ( std::size_t i = 1; i < list.size( ); ++i )
			{
				auto path = list[ i ].resource_path;
				std::ranges::transform( path, path.begin( ), [ ]( unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
				if ( path.contains( key ) ) return static_cast<int>( i );
			}
			return -1;
		}

		// Ceus de fabrica (pak01 de todo mundo; scene.cpp skybox_paths + extras).
		constexpr const char* k_overcast{ "sky_overcast_01" };
		constexpr const char* k_rain_night{ "sky_rain_night_01" };
		constexpr const char* k_sunset{ "cs_italy_s2_skybox_sunset" };
		constexpr const char* k_cloudy{ "rush_cloudy_01a" };

		// 10-11: so ceu de FABRICA (custom instalado pelo usuario saiu: nao vem
		// na DLL, o preset ficava diferente pra cada um). O tema vem do sky_color.
		void sky( const char* base )
		{
			const auto found = find_sky( base );
			if ( found <= 0 ) return;
			auto& s = settings::g_world.m_scene.skybox;
			on( s.custom_skybox, true );
			set( s.selected_skybox, found );
		}

		// Shader sky embutido (assets/sky_shaders, bytecode na DLL): pack + ceu
		// do slider "sky". Cores = amphs_colorize (claro -> primary, escuro ->
		// secondary; branco/branco = cor original). So ceus leves: medidos em
		// 1080p tela cheia na 3060 (run_sky_shader_tests.bat hw), todos < 6 ms;
		// os de nuvem (protean/soft/pbr clouds, storm) custam 25-76 ms.
		void shader_sky( const char* pack, int index, xdraw::color primary, xdraw::color secondary, float brightness = 1.0f )
		{
			auto& s = settings::g_world.m_scene.skybox;
			on( s.shader_sky, true );
			raw( s.shader_sky_pack.value, std::string{ pack } );
			// troca so a entrada "pack:..." do texto de valores (os outros packs
			// do usuario ficam); parametro ausente = default do pack
			std::string values{};
			std::string_view all{ s.shader_sky_values.value };
			const std::string prefix = std::string{ pack } + ':';
			while ( !all.empty( ) )
			{
				const auto end = std::min( all.find( ';' ), all.size( ) );
				const auto entry = all.substr( 0, end );
				all.remove_prefix( std::min( end + 1, all.size( ) ) );
				if ( entry.empty( ) || entry.starts_with( prefix ) ) continue;
				values.append( entry );
				values.push_back( ';' );
			}
			values += prefix + "sky=" + std::to_string( index );
			raw( s.shader_sky_values.value, values );
			set( s.shader_sky_primary, primary );
			set( s.shader_sky_secondary, secondary );
			set( s.shader_sky_brightness, brightness );
			set( s.shader_sky_speed, 1.0f );
			set( s.shader_sky_rotation, 0.0f );
			set( s.shader_sky_tilt, 0.0f );
			set( s.shader_sky_spin, 0.0f );
		}

		void sky_color( xdraw::color sky_rgb, xdraw::color cloud, xdraw::color sun )
		{
			auto& s = settings::g_world.m_scene.skybox;
			on( s.custom_color, true );
			set( s.skybox_color, sky_rgb );
			set( s.cloud_color, cloud );
			set( s.sun_color, sun );
		}

		void light( xdraw::color color, float intensity )
		{
			auto& sc = settings::g_world.m_scene;
			on( sc.lighting, true );
			set( sc.lighting_color, color );
			set( sc.lighting_intensity, intensity );
		}

		void sun( float yaw, float height )
		{
			auto& sc = settings::g_world.m_scene;
			on( sc.sun_direction, true );
			set( sc.sun_yaw, yaw );
			set( sc.sun_height, height );
		}

		void world_color( xdraw::color color )
		{
			auto& sc = settings::g_world.m_scene;
			on( sc.world_setting, true );
			set( sc.world_color, color );
		}

		void night( int mode, float strength )
		{
			auto& sc = settings::g_world.m_scene;
			set( sc.time_of_day, mode );
			set( sc.time_of_day_strength, strength );
			// Luminarias do mapa acesas (modo auto: so acendem se o tint escurecer
			// de verdade — preset de noite fraca fica com as luzes discretas).
			on( sc.night_lights, true );
			set( sc.night_lights_mode, 0 );
		}

		void exposure( float factor )
		{
			auto& sc = settings::g_world.m_scene;
			on( sc.exposure, true );
			set( sc.exposure_value, factor );
		}

		void fog( float density, float anisotropy, float distance, xdraw::color color )
		{
			auto& w = settings::g_world.m_weather;
			on( settings::g_misc.m_removals.fog, false );   // remove fog ganha do fog custom
			on( w.fog_enabled, true );
			set( w.fog_density, density );
			set( w.fog_anisotropy, anisotropy );
			set( w.fog_draw_distance, distance );
			set( w.fog_color, color );
		}

		void particle( world_weather::type type, float quantity, float speed, float size, xdraw::color color )
		{
			const auto index = world_weather::index( type );
			if ( index < 0 ) return;
			auto& w = settings::g_world.m_weather;
			auto& e = w.per_effect[ static_cast<std::size_t>( index ) ];
			on( w.enabled, true );
			raw( w.effects.values[ index ], true );
			set( e.quantity, quantity );
			set( e.speed, speed );
			set( e.size, size );
			set( e.color, color );
		}

		void rain_fx( float splash, float ripples, float mist, float volume )
		{
			auto& w = settings::g_world.m_weather;
			on( w.rain_fx, true );
			set( w.rain_splash, splash );
			set( w.rain_ripples, ripples );
			set( w.rain_mist, mist );
			on( w.rain_sound, volume > 0.0f );
			set( w.rain_sound_volume, volume );
		}

		void lightning( float interval, float intensity, float thunder_volume )
		{
			auto& w = settings::g_world.m_weather;
			on( w.lightning, true );
			set( w.lightning_style, 0 );   // natural (storm)
			set( w.lightning_interval, interval );
			set( w.lightning_intensity, intensity );
			on( w.thunder_sound, thunder_volume > 0.0f );
			set( w.thunder_sound_volume, thunder_volume );
		}

		void wind( float strength, float turbulence )
		{
			auto& w = settings::g_world.m_weather;
			on( w.wind, true );
			set( w.wind_strength, strength );
			set( w.wind_turbulence, turbulence );
		}

		void wet( float density, float speed )
		{
			auto& w = settings::g_world.m_weather;
			on( w.wetness, true );
			set( w.wetness_density, density );
			set( w.wetness_speed, speed );
		}

		// 10-07 tinha saido dos presets (xadrez nos ladrilhos da Mirage); volta
		// 10-11 a pedido. patches >= 0.5: no lmg de 2 camadas so a camada 2 vira
		// poca (pintura do artista) e o ladrilho claro da camada 1 nao "acende";
		// reflexo moderado segura o contraste de roughness do env.
		void puddles( float coverage, float reflection, float patches )
		{
			auto& w = settings::g_world.m_weather;
			on( w.puddles, true );
			set( w.puddles_amount, coverage );
			set( w.puddles_reflection, reflection );
			set( w.puddles_ripple, patches );
		}

		void bloom( float value )
		{
			auto& sc = settings::g_world.m_scene;
			on( sc.bloom, true );
			set( sc.bloom_value, value );
		}

		// color grading "custom" (preset 5) com os 9 sliders
		void grade( float exposure_ev, float contrast, float saturation, float temperature, float tint,
					float shadows, float highlights, float teal_orange, float glow )
		{
			auto& sc = settings::g_world.m_scene;
			on( sc.color_grading, true );
			set( sc.color_grading_preset, 5 );
			set( sc.grade_exposure, exposure_ev );
			set( sc.grade_contrast, contrast );
			set( sc.grade_saturation, saturation );
			set( sc.grade_temperature, temperature );
			set( sc.grade_tint, tint );
			set( sc.grade_shadows, shadows );
			set( sc.grade_highlights, highlights );
			set( sc.grade_split, teal_orange );
			set( sc.grade_glow, glow );
		}

		void grain( float intensity )
		{
			auto& sc = settings::g_world.m_scene;
			on( sc.film_grain, true );
			set( sc.film_grain_intensity, intensity );
			set( sc.film_grain_size, 1.5f );
			on( sc.film_grain_animated, true );
		}

		void vignette( xdraw::color color, float strength, float radius = 0.55f, float softness = 0.5f )
		{
			auto& sc = settings::g_world.m_scene;
			on( sc.vignette, true );
			set( sc.vignette_color, color );
			set( sc.vignette_strength, strength );
			set( sc.vignette_radius, radius );
			set( sc.vignette_softness, softness );
		}

		void god_rays( xdraw::color color, float intensity )
		{
			auto& sc = settings::g_world.m_scene;
			on( sc.god_rays, true );
			set( sc.god_rays_color, color );
			set( sc.god_rays_intensity, intensity );
		}

		void motion_blur( float amount )
		{
			auto& sc = settings::g_world.m_scene;
			on( sc.motion_blur, true );
			set( sc.motion_blur_amount, amount );
		}

		// neve no chao (material real) + no topo dos objetos + neve funda (malha 3D)
		void snow( float coverage, float depth, float ground, float drifts, float softness )
		{
			auto& w = settings::g_world.m_weather;
			on( w.snow_cover, true );
			set( w.snow_cover_amount, coverage );
			set( w.snow_cover_color, rgb( 240, 245, 255 ) );
			set( w.snow_cover_sparkle, 0.6f );
			on( w.snow_cover_tops_off, false );
			on( w.snow_on_objects, true );
			// geada nativa do jogo em maos/luvas/armas (world/impl/frost.cpp)
			on( w.frost, true );
			on( w.deep_snow, true );
			set( w.deep_snow_level, 5 );
			set( w.deep_snow_depth, depth );
			set( w.deep_snow_ground, ground );
			set( w.deep_snow_drifts, drifts );
			set( w.deep_snow_softness, softness );
		}

		using wt = world_weather::type;

		// ── presets ────────────────────────────────────────────────────────
		// Valores de partida: calibrar em jogo. Ceu: shader sky embutido nos de
		// noite/fantasia; nos nublados/dia, ceu de fabrica + tint (nuvem por
		// shader custa 25-76 ms).

		// Referencia: clipe "in my restless dreams, i see that town" (Nuke).
		// Nevoa branca densa que engole tudo a ~20 m, ceu branco chapado que
		// some na nevoa, chuva fina, chao molhado, cor lavada e fria, halo nas
		// luzes internas, motion blur e grao leve.
		void preset_silent_hill( )
		{
			// sempre o overcast de fabrica: o look e o mesmo pra todo mundo
			sky( k_overcast );
			sky_color( rgb( 205, 203, 212 ), rgb( 215, 213, 220 ), rgb( 180, 180, 190 ) );
			light( rgb( 205, 208, 220 ), 0.5f );
			world_color( rgb( 222, 222, 232 ) );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.9f, 0.12f, 2200.0f, rgb( 198, 196, 206 ) );
			particle( wt::rain, 70.0f, 1.25f, 0.7f, rgb( 215, 218, 228, 95 ) );
			rain_fx( 0.6f, 0.9f, 1.2f, 45.0f );
			wet( 1.6f, 0.6f );
			puddles( 0.3f, 0.45f, 0.6f );
			wind( 0.8f, 1.0f );
			bloom( 1.35f );
			motion_blur( 0.5f );
			grade( 0.05f, 0.86f, 0.55f, -0.06f, 0.06f, 0.10f, -0.05f, 0.0f, 0.35f );
			grain( 0.18f );
			vignette( rgb( 18, 16, 22 ), 0.3f, 0.6f, 0.55f );
		}

		// Noite de verdade: time of day night + exposicao travada (o jogo nao
		// clareia de volta), ceu estrelado se instalado, luzes do mapa estourando.
		void preset_real_night( )
		{
			night( 4, 1.0f );
			exposure( 0.6f );
			on( settings::g_misc.m_removals.fullbright, false );
			shader_sky( "amphs_skies", 1, rgb( 150, 255, 200 ), rgb( 10, 18, 45 ), 0.8f );   // aurora borealis
			bloom( 1.3f );
			grade( 0.0f, 1.08f, 0.7f, -0.22f, 0.0f, -0.04f, 0.05f, 0.0f, 0.3f );
			vignette( rgb( 0, 0, 8 ), 0.45f, 0.5f, 0.5f );
		}

		void preset_storm( )
		{
			sky( k_rain_night );
			sky_color( rgb( 150, 158, 175 ), rgb( 120, 128, 145 ), rgb( 140, 140, 150 ) );
			light( rgb( 150, 165, 190 ), 0.45f );
			world_color( rgb( 170, 178, 196 ) );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.55f, 0.3f, 4000.0f, rgb( 92, 100, 115 ) );
			particle( wt::rain, 220.0f, 1.6f, 1.0f, rgb( 200, 210, 225, 130 ) );
			rain_fx( 1.5f, 1.5f, 0.8f, 70.0f );
			lightning( 6.0f, 1.4f, 80.0f );
			wind( 4.0f, 2.0f );
			wet( 2.4f, 1.0f );
			puddles( 0.5f, 0.6f, 0.6f );
			auto& w = settings::g_world.m_weather;
			on( w.rain_droplets, true );
			set( w.rain_droplets_intensity, 0.8f );
			bloom( 1.1f );
			grade( -0.05f, 1.1f, 0.72f, -0.15f, 0.0f, -0.05f, 0.0f, 0.1f, 0.15f );
			vignette( rgb( 0, 0, 0 ), 0.4f );
		}

		void preset_halloween( )
		{
			night( 4, 0.55f );
			exposure( 0.8f );
			shader_sky( "amphs_skies", 7, rgb( 255, 140, 50 ), rgb( 45, 10, 70 ) );   // nebula
			light( rgb( 255, 120, 40 ), 0.6f );
			sun( 200.0f, 15.0f );
			world_color( rgb( 205, 170, 225 ) );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.4f, 0.35f, 3500.0f, rgb( 95, 45, 120 ) );
			particle( wt::autumn_leaves, 70.0f, 1.0f, 1.0f, rgb( 255, 140, 40, 210 ) );
			particle( wt::fireflies, 120.0f, 0.8f, 1.2f, rgb( 255, 110, 20, 230 ) );
			lightning( 10.0f, 0.8f, 55.0f );
			wind( 1.5f, 1.0f );
			bloom( 1.3f );
			grade( -0.05f, 1.15f, 1.1f, 0.12f, 0.22f, -0.1f, 0.0f, 0.35f, 0.2f );
			grain( 0.12f );
			vignette( rgb( 40, 0, 55 ), 0.5f );
		}

		void preset_christmas( )
		{
			sky( k_overcast );
			sky_color( rgb( 225, 235, 255 ), rgb( 240, 245, 255 ), rgb( 255, 240, 220 ) );
			light( rgb( 205, 222, 255 ), 0.75f );
			world_color( rgb( 228, 236, 255 ) );
			fog( 0.3f, 0.4f, 6000.0f, rgb( 210, 222, 240 ) );
			particle( wt::snow, 160.0f, 1.0f, 1.0f, rgb( 255, 255, 255, 210 ) );
			particle( wt::fireflies, 50.0f, 0.5f, 1.0f, rgb( 255, 200, 90, 230 ) );
			snow( 0.6f, 8.0f, 1.5f, 0.6f, 0.6f );
			wind( 1.0f, 1.0f );
			bloom( 1.0f );
			grade( 0.05f, 1.05f, 0.95f, -0.2f, 0.0f, 0.04f, 0.08f, 0.0f, 0.25f );
			vignette( rgb( 15, 25, 55 ), 0.3f );
		}

		void preset_neon( )
		{
			night( 4, 0.7f );
			exposure( 0.8f );
			shader_sky( "sky_pack_2", 3, rgb( 255, 255, 255 ), rgb( 255, 255, 255 ) );   // synthwave sunset
			light( rgb( 255, 70, 210 ), 0.55f );
			world_color( rgb( 175, 160, 230 ) );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.3f, 0.3f, 5000.0f, rgb( 150, 30, 170 ) );
			particle( wt::rain, 100.0f, 1.3f, 0.8f, rgb( 170, 230, 255, 140 ) );
			rain_fx( 1.2f, 1.2f, 0.5f, 45.0f );
			wet( 2.2f, 0.8f );
			puddles( 0.4f, 0.7f, 0.6f );
			bloom( 1.7f );
			auto& sc = settings::g_world.m_scene;
			on( sc.chromatic_aberration, true );
			set( sc.chromatic_aberration_amount, 0.6f );
			god_rays( rgb( 255, 80, 220 ), 0.7f );
			grade( 0.0f, 1.2f, 1.35f, -0.1f, 0.35f, -0.12f, 0.1f, 0.0f, 0.45f );
			vignette( rgb( 35, 0, 70 ), 0.45f );
		}

		void preset_apocalypse( )
		{
			shader_sky( "sky_pack_1", 3, rgb( 255, 150, 60 ), rgb( 60, 10, 0 ) );   // fire vortex
			light( rgb( 255, 95, 35 ), 0.9f );
			sun( 60.0f, 10.0f );
			world_color( rgb( 255, 205, 165 ) );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.55f, 0.3f, 3500.0f, rgb( 150, 80, 40 ) );
			particle( wt::ash, 200.0f, 1.2f, 1.0f, rgb( 75, 65, 60, 210 ) );
			particle( wt::fireflies, 100.0f, 1.5f, 0.9f, rgb( 255, 90, 20, 230 ) );
			lightning( 7.0f, 1.2f, 70.0f );
			wind( 3.5f, 1.5f );
			bloom( 1.3f );
			god_rays( rgb( 255, 140, 60 ), 1.0f );
			grade( -0.1f, 1.25f, 0.7f, 0.45f, 0.05f, -0.15f, 0.05f, 0.25f, 0.2f );
			grain( 0.25f );
			vignette( rgb( 40, 10, 0 ), 0.6f );
		}

		// Fim de tarde: sol baixo dourado, sombras longas, raios de luz, poeira
		// no ar. Ceu = por do sol da Italy (todo mundo tem).
		void preset_golden_hour( )
		{
			sky( k_sunset );
			sky_color( rgb( 255, 215, 170 ), rgb( 255, 190, 140 ), rgb( 255, 200, 120 ) );
			light( rgb( 255, 170, 90 ), 1.05f );
			sun( 250.0f, 12.0f );
			world_color( rgb( 255, 236, 210 ) );
			fog( 0.22f, 0.6f, 7000.0f, rgb( 240, 180, 120 ) );
			particle( wt::fireflies, 40.0f, 0.4f, 0.7f, rgb( 255, 220, 160, 140 ) );
			god_rays( rgb( 255, 200, 130 ), 1.0f );
			bloom( 1.25f );
			grade( 0.05f, 1.08f, 1.12f, 0.3f, 0.04f, 0.0f, 0.06f, 0.3f, 0.3f );
			vignette( rgb( 40, 20, 0 ), 0.35f );
		}

		// Tempestade de areia: parede laranja-marrom, vento forte, poeira.
		void preset_sandstorm( )
		{
			sky( k_overcast );
			sky_color( rgb( 230, 175, 110 ), rgb( 220, 160, 100 ), rgb( 255, 210, 150 ) );
			light( rgb( 255, 200, 140 ), 0.6f );
			world_color( rgb( 245, 215, 175 ) );
			fog( 0.85f, 0.15f, 2600.0f, rgb( 190, 140, 85 ) );
			particle( wt::ash, 260.0f, 2.2f, 0.8f, rgb( 200, 150, 95, 170 ) );
			wind( 5.0f, 2.5f );
			bloom( 0.9f );
			grade( 0.0f, 0.95f, 0.75f, 0.4f, 0.02f, 0.06f, -0.05f, 0.15f, 0.2f );
			grain( 0.15f );
			vignette( rgb( 60, 35, 10 ), 0.45f );
		}

		// Ar toxico: nevoa verde, ceu doente, cinzas esverdeadas.
		void preset_toxic( )
		{
			sky( k_overcast );
			sky_color( rgb( 170, 230, 120 ), rgb( 140, 200, 90 ), rgb( 200, 255, 120 ) );
			light( rgb( 170, 230, 110 ), 0.6f );
			world_color( rgb( 200, 230, 180 ) );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.65f, 0.25f, 3200.0f, rgb( 90, 140, 50 ) );
			particle( wt::ash, 140.0f, 0.6f, 1.0f, rgb( 140, 200, 80, 170 ) );
			particle( wt::fireflies, 60.0f, 0.5f, 0.8f, rgb( 160, 255, 60, 220 ) );
			wind( 1.2f, 1.0f );
			bloom( 1.2f );
			grade( -0.05f, 1.15f, 0.8f, 0.0f, -0.35f, -0.08f, 0.0f, 0.0f, 0.25f );
			grain( 0.2f );
			vignette( rgb( 10, 30, 0 ), 0.5f );
		}

		// Lua de sangue: noite vermelha, cinzas, raios.
		void preset_blood_moon( )
		{
			night( 4, 0.7f );
			exposure( 0.75f );
			shader_sky( "sky_pack_1", 5, rgb( 255, 60, 40 ), rgb( 25, 0, 0 ) );   // kerr black hole = eclipse
			light( rgb( 255, 50, 40 ), 0.7f );
			world_color( rgb( 230, 160, 160 ) );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.45f, 0.3f, 4000.0f, rgb( 110, 15, 15 ) );
			particle( wt::ash, 160.0f, 0.9f, 1.0f, rgb( 120, 30, 25, 200 ) );
			lightning( 9.0f, 0.9f, 60.0f );
			bloom( 1.3f );
			grade( -0.05f, 1.2f, 0.9f, 0.25f, 0.15f, -0.12f, 0.0f, 0.0f, 0.25f );
			vignette( rgb( 60, 0, 0 ), 0.55f );
		}

		// Nevasca: neve pesada de lado, branco por todo lado, frio.
		void preset_blizzard( )
		{
			sky( k_overcast );
			sky_color( rgb( 220, 230, 245 ), rgb( 235, 240, 250 ), rgb( 230, 235, 255 ) );
			light( rgb( 210, 225, 255 ), 0.55f );
			world_color( rgb( 225, 235, 250 ) );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.85f, 0.15f, 2800.0f, rgb( 215, 225, 240 ) );
			particle( wt::snow, 300.0f, 2.2f, 1.1f, rgb( 255, 255, 255, 230 ) );
			snow( 0.9f, 16.0f, 2.5f, 0.95f, 0.85f );
			wind( 5.0f, 3.0f );
			motion_blur( 0.35f );
			bloom( 1.0f );
			grade( 0.08f, 0.92f, 0.7f, -0.35f, 0.0f, 0.1f, 0.05f, 0.0f, 0.2f );
			vignette( rgb( 20, 30, 50 ), 0.3f );
		}

		// Filme noir: preto e branco, chuva, grao forte, contraste alto.
		void preset_noir( )
		{
			sky( k_overcast );
			light( rgb( 230, 230, 230 ), 0.7f );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.35f, 0.4f, 5000.0f, rgb( 120, 120, 120 ) );
			particle( wt::rain, 120.0f, 1.4f, 0.9f, rgb( 220, 220, 220, 120 ) );
			rain_fx( 1.0f, 1.0f, 0.6f, 50.0f );
			wet( 2.0f, 0.8f );
			puddles( 0.4f, 0.55f, 0.6f );
			bloom( 1.0f );
			grade( -0.05f, 1.35f, 0.0f, 0.0f, 0.0f, -0.15f, 0.1f, 0.0f, 0.2f );
			grain( 0.35f );
			vignette( rgb( 0, 0, 0 ), 0.6f, 0.5f, 0.5f );
		}

		// Primavera: sakura caindo, borboletas, luz macia e tons pastel.
		void preset_spring( )
		{
			sky( k_cloudy );
			sky_color( rgb( 255, 225, 240 ), rgb( 255, 235, 245 ), rgb( 255, 240, 230 ) );
			light( rgb( 255, 235, 240 ), 0.95f );
			world_color( rgb( 255, 240, 245 ) );
			fog( 0.15f, 0.6f, 8000.0f, rgb( 255, 210, 230 ) );
			particle( wt::sakura, 140.0f, 0.8f, 1.0f, rgb( 255, 190, 215, 230 ) );
			particle( wt::butterflies, 40.0f, 0.8f, 1.0f, rgb( 255, 255, 255, 230 ) );
			wind( 1.2f, 1.0f );
			bloom( 1.2f );
			grade( 0.1f, 0.95f, 1.1f, 0.05f, 0.12f, 0.08f, 0.05f, 0.0f, 0.4f );
			vignette( rgb( 60, 20, 40 ), 0.25f );
		}

		// Debaixo d'agua: nevoa azul-esverdeada densa, luz filtrada, particulas
		// boiando, tela ondulando de leve.
		void preset_underwater( )
		{
			shader_sky( "amphs_skies", 8, rgb( 150, 240, 255 ), rgb( 0, 40, 60 ) );   // vortex = caustica
			light( rgb( 90, 180, 210 ), 0.6f );
			world_color( rgb( 150, 205, 225 ) );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.9f, 0.1f, 1900.0f, rgb( 20, 85, 115 ) );
			particle( wt::fireflies, 160.0f, 0.3f, 0.5f, rgb( 200, 240, 255, 130 ) );
			auto& sc = settings::g_world.m_scene;
			on( sc.psychedelic, true );
			set( sc.psychedelic_chroma, 0.15f );
			set( sc.psychedelic_chroma_speed, 0.5f );
			set( sc.psychedelic_hue_speed, 0.0f );
			on( sc.psychedelic_swirl, false );
			on( sc.psychedelic_kaleido, false );
			on( sc.psychedelic_wave, true );
			set( sc.psychedelic_wave_amp, 0.004f );
			set( sc.psychedelic_wave_freq, 6.0f );
			god_rays( rgb( 150, 230, 255 ), 0.8f );
			motion_blur( 0.4f );
			bloom( 1.2f );
			grade( 0.0f, 0.95f, 0.85f, -0.4f, -0.1f, 0.05f, 0.0f, 0.0f, 0.3f );
			vignette( rgb( 0, 20, 30 ), 0.5f );
		}

		// Noite de verao: ceu estrelado, vagalumes, nevoa azul baixa.
		void preset_summer_night( )
		{
			night( 4, 0.8f );
			exposure( 0.75f );
			shader_sky( "sky_pack_1", 0, rgb( 230, 235, 255 ), rgb( 5, 10, 30 ), 0.9f );   // spiral galaxy
			light( rgb( 140, 170, 255 ), 0.5f );
			on( settings::g_misc.m_removals.fullbright, false );
			fog( 0.25f, 0.4f, 6000.0f, rgb( 20, 35, 70 ) );
			particle( wt::fireflies, 160.0f, 0.6f, 1.0f, rgb( 200, 255, 90, 230 ) );
			particle( wt::shooting_stars, 60.0f, 1.0f, 1.0f, rgb( 255, 255, 255, 200 ) );
			bloom( 1.4f );
			grade( 0.0f, 1.05f, 0.9f, -0.15f, 0.0f, -0.03f, 0.05f, 0.0f, 0.35f );
			vignette( rgb( 0, 5, 20 ), 0.4f );
		}

	} // namespace

	void apply( int preset )
	{
		preset = std::clamp( preset, 0, k_count - 1 );
		if ( preset == g_applied ) return;
		g_applied = preset;

		// Volta pro estado de antes (snapshot) antes de qualquer coisa: trocar
		// de preset nunca herda sobra do anterior.
		const bool had_snapshot = g_has_snapshot;
		if ( had_snapshot ) restore( );

		if ( preset == off )
		{
			// Sem snapshot (config carregada ja com preset): base neutra = vanilla.
			if ( !had_snapshot )
			{
				neutral( );
				g_snapshot.clear( );
			}
			return;
		}

		g_has_snapshot = true;
		neutral( );
		switch ( preset )
		{
		case silent_hill: preset_silent_hill( ); break;
		case real_night: preset_real_night( ); break;
		case storm: preset_storm( ); break;
		case halloween: preset_halloween( ); break;
		case christmas: preset_christmas( ); break;
		case neon: preset_neon( ); break;
		case apocalypse: preset_apocalypse( ); break;
		case golden_hour: preset_golden_hour( ); break;
		case sandstorm: preset_sandstorm( ); break;
		case toxic: preset_toxic( ); break;
		case blood_moon: preset_blood_moon( ); break;
		case blizzard: preset_blizzard( ); break;
		case noir: preset_noir( ); break;
		case spring: preset_spring( ); break;
		case underwater: preset_underwater( ); break;
		case summer_night: preset_summer_night( ); break;
		default: break;
		}
	}

} // namespace features::world::atmosphere
