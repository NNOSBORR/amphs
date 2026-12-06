#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/settings.hpp>
#include <bit>

#include "../time_of_day.hpp"

namespace features::world::time_of_day {

	namespace {

		// Um "look" de hora do dia. So floats, pra mistura/suavizacao ser um
		// loop sobre um array (bit_cast) em vez de 17 linhas por operacao.
		struct look
		{
			std::array<float, 3> sky;       // multiplicador do tint do ceu
			std::array<float, 3> world;     // multiplicador da cor do mundo
			std::array<float, 3> sun;       // multiplicador da cor do sol (inclui intensidade)
			float disc;                     // sprite do sol
			float pitch;                    // altura do sol em graus (5..89)
			float yaw;                      // deslocamento do yaw do sol em graus
			float fog;                      // 0..1
			std::array<float, 3> fog_color; // 0..1
			float bloom;                    // 0..1
		};
		constexpr std::size_t k_look_floats{ sizeof( look ) / sizeof( float ) };
		static_assert( sizeof( look ) == k_look_floats * sizeof( float ) );
		using look_array = std::array<float, k_look_floats>;

		// Valores: noon e neutro (1 = mapa como e). Noite = ceu bem escuro e
		// azul, mundo azulado ~40%, sol vira "lua" fraca e fria, sprite do sol
		// some, fog azul escuro e bloom mais forte pras luzes estourarem.
		// Amanhecer/por do sol = sol baixo (sombra longa), laranja/rosa.
		constexpr look k_dawn{
			{ 1.00f, 0.74f, 0.66f }, { 0.94f, 0.82f, 0.78f }, { 1.15f, 0.66f, 0.45f },
			1.00f, 12.0f, -75.0f, 0.30f, { 0.82f, 0.62f, 0.58f }, 0.30f };
		constexpr look k_noon{
			{ 1.00f, 1.00f, 1.00f }, { 1.00f, 1.00f, 1.00f }, { 1.05f, 1.02f, 0.98f },
			1.00f, 70.0f, 0.0f, 0.00f, { 0.75f, 0.80f, 0.90f }, 0.00f };
		constexpr look k_sunset{
			{ 1.05f, 0.62f, 0.44f }, { 0.96f, 0.76f, 0.64f }, { 1.30f, 0.60f, 0.30f },
			1.10f, 9.0f, 75.0f, 0.18f, { 0.90f, 0.55f, 0.38f }, 0.35f };
		constexpr look k_night{
			{ 0.16f, 0.22f, 0.42f }, { 0.38f, 0.44f, 0.64f }, { 0.18f, 0.26f, 0.50f },
			0.00f, 38.0f, 120.0f, 0.45f, { 0.06f, 0.09f, 0.17f }, 0.60f };
		// Yaw nunca cruza +-180: o "sol" (lua) volta de 150 pra -75 durante a
		// madrugada em vez de dar a volta. Assim a mistura por peso (strength)
		// e a suavizacao sao lineares e continuas, sem salto de 360 graus.
		constexpr look k_midnight{
			{ 0.06f, 0.08f, 0.18f }, { 0.24f, 0.28f, 0.44f }, { 0.10f, 0.14f, 0.30f },
			0.00f, 55.0f, 150.0f, 0.60f, { 0.03f, 0.045f, 0.09f }, 0.85f };

		struct cycle_key
		{
			float hour;
			look value;
		};
		// Ciclo de 24 h: meia-noite 0h -> amanhecer 6h -> meio-dia 12h ->
		// por do sol 18h -> noite 21h -> meia-noite 24h.
		constexpr std::array<cycle_key, 6> k_cycle{ {
			{ 0.0f, k_midnight },
			{ 6.0f, k_dawn },
			{ 12.0f, k_noon },
			{ 18.0f, k_sunset },
			{ 21.0f, k_night },
			{ 24.0f, k_midnight },
		} };

		[[nodiscard]] look mix( const look& a, const look& b, float t )
		{
			const auto fa = std::bit_cast<look_array>( a );
			const auto fb = std::bit_cast<look_array>( b );
			look_array out{};
			for ( std::size_t i = 0; i < k_look_floats; ++i )
			{
				out[ i ] = fa[ i ] + ( fb[ i ] - fa[ i ] ) * t;
			}
			return std::bit_cast<look>( out );
		}

		[[nodiscard]] look sample_cycle( float hour )
		{
			for ( std::size_t i = 0; i + 1 < k_cycle.size( ); ++i )
			{
				const auto& a = k_cycle[ i ];
				const auto& b = k_cycle[ i + 1 ];
				if ( hour > b.hour )
				{
					continue;
				}
				auto t = std::clamp( ( hour - a.hour ) / ( b.hour - a.hour ), 0.0f, 1.0f );
				t = t * t * ( 3.0f - 2.0f * t ); // smoothstep: cada keyframe "assenta"
				return mix( a.value, b.value, t );
			}
			return k_cycle.back( ).value;
		}

		[[nodiscard]] const look& preset( int selected )
		{
			switch ( selected )
			{
			case dawn: return k_dawn;
			case sunset: return k_sunset;
			case night: return k_night;
			case midnight: return k_midnight;
			case noon:
			default: return k_noon;
			}
		}

		[[nodiscard]] double seconds_now( )
		{
			return std::chrono::duration<double>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
		}

		[[nodiscard]] float finite_or( float value, float fallback )
		{
			return std::isfinite( value ) ? value : fallback;
		}

		[[nodiscard]] state make_state( const look& l, float w )
		{
			const auto weigh = [ w ]( float v ) { return 1.0f + ( v - 1.0f ) * w; };
			state s{};
			s.weight = w;
			for ( std::size_t i = 0; i < 3; ++i )
			{
				s.sky[ i ] = weigh( l.sky[ i ] );
				s.world[ i ] = weigh( l.world[ i ] );
				s.sun_light[ i ] = weigh( l.sun[ i ] );
			}
			s.sun_disc = weigh( l.disc );
			s.sun_pitch = std::clamp( l.pitch, 5.0f, 89.0f );
			s.sun_yaw_offset = l.yaw * w;
			s.fog = std::clamp( l.fog, 0.0f, 1.0f ) * w;
			s.fog_color = l.fog_color;
			s.bloom = std::clamp( l.bloom, 0.0f, 1.0f ) * w;
			return s;
		}

		// Estado da thread do jogo (so update/on_level_shutdown mexem).
		look g_shown{ k_noon };
		float g_shown_weight{};
		bool g_running{};
		int g_last_mode{ off };
		double g_cycle_start{};
		double g_last_update{};

		// Snapshot publicado: anel de 4. O escritor (1x por frame) so reusa um
		// slot 3 frames depois, entao um leitor que copia ~100 bytes nunca
		// pega o slot sendo reescrito.
		std::array<state, 4> g_ring{};
		std::atomic<unsigned> g_ring_index{};

		void publish( const state& s )
		{
			const auto next = ( g_ring_index.load( std::memory_order_relaxed ) + 1u ) & 3u;
			g_ring[ next ] = s;
			g_ring_index.store( next, std::memory_order_release );
			g_active.store( true, std::memory_order_release );
		}

		void deactivate( )
		{
			g_active.store( false, std::memory_order_release );
			g_running = false;
			g_shown_weight = 0.0f;
		}

		// Cor original do(s) light_environment, por objeto (mesmo esquema da
		// tabela do sun direction): o engine pode nao reescrever +0xE4 a cada
		// frame, entao multiplicar o valor corrente acumularia. Guardamos o
		// original e o que escrevemos; se o corrente != escrito, o engine
		// atualizou a luz e o corrente vira o novo original.
		constexpr std::size_t k_light_color_offset{ 0xE4 };
		constexpr std::size_t k_max_lights{ 32 };
		struct light_slot
		{
			std::uintptr_t object{};
			std::array<float, 3> original{};
			std::array<float, 3> patched{};
		};
		std::mutex g_light_mutex{};
		std::array<light_slot, k_max_lights> g_lights{};
		std::size_t g_light_count{};
		std::atomic<std::size_t> g_light_count_hint{};

		[[nodiscard]] bool sane_color( const std::array<float, 3>& c )
		{
			return std::ranges::all_of( c, []( float v ) { return std::isfinite( v ) && v >= 0.0f && v < 100000.0f; } );
		}

	} // namespace

	void update( )
	{
		const auto& cfg = settings::g_world.m_scene;
		const auto selected = std::clamp( cfg.time_of_day.value, static_cast<int>( off ), static_cast<int>( k_mode_count ) - 1 );
		const auto now = seconds_now( );
		auto dt = g_last_update > 0.0 ? now - g_last_update : 0.0;
		g_last_update = now;

		if ( selected == off && !g_running )
		{
			g_last_mode = off;
			return;
		}

		if ( selected == cycle && g_last_mode != cycle )
		{
			g_cycle_start = now;
		}
		g_last_mode = selected;

		// Off: o look fica onde esta e so o peso cai a zero (fade de saida).
		auto target = g_shown;
		auto target_weight = 0.0f;
		if ( selected != off )
		{
			if ( selected == cycle )
			{
				const auto day_minutes = std::clamp( finite_or( cfg.time_of_day_day_length.value, 10.0f ), 1.0f, 120.0f );
				const auto start_hour = std::clamp( finite_or( cfg.time_of_day_start_hour.value, 6.0f ), 0.0f, 24.0f );
				const auto elapsed_hours = ( now - g_cycle_start ) / ( static_cast<double>( day_minutes ) * 60.0 ) * 24.0;
				auto hour = std::fmod( static_cast<double>( start_hour ) + elapsed_hours, 24.0 );
				if ( hour < 0.0 ) hour += 24.0;
				target = sample_cycle( static_cast<float>( hour ) );
			}
			else
			{
				target = preset( selected );
			}
			target_weight = std::clamp( finite_or( cfg.time_of_day_strength.value, 1.0f ), 0.0f, 1.0f );
		}

		if ( !g_running )
		{
			// Entrando: o look ja nasce no alvo e so o peso sobe do zero.
			g_shown = target;
			g_shown_weight = 0.0f;
			g_running = true;
			dt = 0.0;
		}

		// Aproximacao exponencial: ~99% do caminho em `transition` segundos.
		// Troca de preset, start hour, strength e o off passam todos por aqui,
		// entao nada salta. Gap grande (load de mapa, pausa) = encaixa direto.
		const auto transition = std::clamp( finite_or( cfg.time_of_day_transition.value, 2.0f ), 0.0f, 10.0f );
		auto factor = 1.0f;
		if ( transition > 0.01f && dt < 1.0 )
		{
			factor = dt > 0.0
				? 1.0f - static_cast<float>( std::exp( -dt * 4.6 / static_cast<double>( transition ) ) )
				: 0.0f;
		}

		g_shown = mix( g_shown, target, factor );
		g_shown_weight += ( target_weight - g_shown_weight ) * factor;

		if ( selected == off && g_shown_weight < 0.002f )
		{
			deactivate( );
			return;
		}

		publish( make_state( g_shown, std::clamp( g_shown_weight, 0.0f, 1.0f ) ) );
	}

	void on_level_shutdown( )
	{
		{
			// Objetos de luz morrem com o mapa: descarta, nunca restaura.
			const std::scoped_lock lock( g_light_mutex );
			g_lights = {};
			g_light_count = 0;
			g_light_count_hint.store( 0, std::memory_order_release );
		}

		// Desligado no menu principal: nao arrasta o fade pro mapa seguinte.
		if ( settings::g_world.m_scene.time_of_day.value == off )
		{
			deactivate( );
		}
	}

	state current( )
	{
		return g_ring[ g_ring_index.load( std::memory_order_acquire ) & 3u ];
	}

	void apply_sun_color( std::uintptr_t object, const std::array<float, 3>* user_color, const state& s )
	{
		if ( !object )
		{
			return;
		}

		// "lighting" ligado: a cor base e absoluta (o toggle reescreve todo
		// frame), entao nao precisa de cache.
		if ( user_color )
		{
			(void) memory::safe_write( object + k_light_color_offset, tint( *user_color, s.sun_light ) );
			return;
		}

		const auto current_color = memory::safe_read<std::array<float, 3>>( object + k_light_color_offset );
		if ( !current_color || !sane_color( *current_color ) )
		{
			return;
		}

		const std::scoped_lock lock( g_light_mutex );

		auto slot = std::size_t{};
		auto found = false;
		for ( ; slot < g_light_count; ++slot )
		{
			if ( g_lights[ slot ].object == object )
			{
				found = true;
				break;
			}
		}

		if ( !found )
		{
			if ( g_light_count >= k_max_lights )
			{
				return;
			}
			slot = g_light_count++;
			g_light_count_hint.store( g_light_count, std::memory_order_release );
			g_lights[ slot ].object = object;
			g_lights[ slot ].original = *current_color;
		}
		else if ( *current_color != g_lights[ slot ].patched )
		{
			g_lights[ slot ].original = *current_color;
		}

		const auto out = tint( g_lights[ slot ].original, s.sun_light );
		if ( memory::safe_write( object + k_light_color_offset, out ) )
		{
			g_lights[ slot ].patched = out;
		}
	}

	void release_sun_color( std::uintptr_t object )
	{
		if ( !object || !has_sun_color_slots( ) )
		{
			return;
		}

		const std::scoped_lock lock( g_light_mutex );
		for ( auto index = std::size_t{}; index < g_light_count; ++index )
		{
			const auto& entry = g_lights[ index ];
			if ( entry.object != object )
			{
				continue;
			}

			// So o objeto entregue pelo callback atual e vivo; e so devolve se
			// ninguem (engine ou "lighting") mexeu depois da nossa escrita.
			const auto current_color = memory::safe_read<std::array<float, 3>>( object + k_light_color_offset );
			if ( current_color && *current_color == entry.patched )
			{
				(void) memory::safe_write( object + k_light_color_offset, entry.original );
			}
			g_lights[ index ] = g_lights[ --g_light_count ];
			g_lights[ g_light_count ] = {};
			g_light_count_hint.store( g_light_count, std::memory_order_release );
			return;
		}
	}

	bool has_sun_color_slots( )
	{
		return g_light_count_hint.load( std::memory_order_acquire ) != 0;
	}

} // namespace features::world::time_of_day
