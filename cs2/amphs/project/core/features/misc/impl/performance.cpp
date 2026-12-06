#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/addresses/interfaces.hpp>
#include <core/settings.hpp>

#include <bit>
#include <cstdio>

#include "../performance.hpp"

// Performance mode. Ver performance.hpp para o desenho geral.
//
// Regras que este arquivo segue:
//  - sem thread_local, sem excecao C++, sem static local com construtor
//    (o build nao tem statics thread-safe): todo estado vive no namespace
//    anonimo, zero-inicializado;
//  - steady_clock para tudo que e por frame (GetTickCount64 = 15,6 ms);
//  - nenhum ponteiro de material/scene object guardado: so c_convar*, que e
//    registro estatico das DLLs do jogo e vive o processo inteiro.

namespace features::misc::performance {

	namespace {

		// ── plano efetivo (preset resolvido) ────────────────────────────────

		struct plan
		{
			bool postfx_off{};
			bool world_fx_off{};
			bool no_3d_skybox{};
			bool no_decals{};
			float shadow_distance{};   // 0 = nao mexe
			bool no_shadows{};
			bool low_particles{};
			int ragdoll_limit{};       // 0 = nao mexe
			bool cosmetic_off{};
			bool high_priority{};
			bool timer_1ms{};
		};

		// Tabela fixa dos presets. balanced = so o que quase nao se ve;
		// max fps = desliga tambem os visuais caros do proprio amphs.
		[[nodiscard]] plan preset_plan( int preset_index )
		{
			plan p{};
			if ( preset_index == balanced )
			{
				p.shadow_distance = 1500.0f;
				p.ragdoll_limit = 4;
				p.cosmetic_off = true;
			}
			else if ( preset_index == max_fps )
			{
				p.postfx_off = true;
				p.world_fx_off = true;
				p.no_3d_skybox = true;
				p.no_decals = true;
				p.shadow_distance = 800.0f;
				p.low_particles = true;
				p.ragdoll_limit = 2;
				p.cosmetic_off = true;
			}
			return p;
		}

		[[nodiscard]] plan resolve_plan( )
		{
			const auto& cfg = settings::g_misc.m_performance;
			const auto preset_index = std::clamp( cfg.preset.value, 0, 3 );
			if ( preset_index == off )
			{
				return {};
			}

			plan p{};
			if ( preset_index == custom )
			{
				p.postfx_off = cfg.postfx_off.value;
				p.world_fx_off = cfg.world_fx_off.value;
				p.no_3d_skybox = cfg.no_3d_skybox.value;
				p.no_decals = cfg.no_decals.value;
				p.shadow_distance = cfg.reduce_shadows.value
					? std::clamp( std::isfinite( cfg.shadow_distance.value ) ? cfg.shadow_distance.value : 1000.0f, 200.0f, 4000.0f )
					: 0.0f;
				p.no_shadows = cfg.no_shadows.value;
				p.low_particles = cfg.low_particles.value;
				p.ragdoll_limit = cfg.fewer_ragdolls.value ? std::clamp( cfg.ragdoll_limit.value, 1, 16 ) : 0;
				p.cosmetic_off = cfg.cosmetic_off.value;
			}
			else
			{
				p = preset_plan( preset_index );
			}

			// Sempre opt-in explicito, em qualquer preset ligado.
			p.high_priority = cfg.high_priority.value;
			p.timer_1ms = cfg.timer_resolution.value;
			return p;
		}

		// Bits lidos pelos pontos de hook (postfx no Present, weather/sky no
		// FSN, decals no stage 12). Um load relaxed por consulta.
		constexpr std::uint32_t k_flag_postfx = 1u << 0;
		constexpr std::uint32_t k_flag_world_fx = 1u << 1;
		constexpr std::uint32_t k_flag_decals = 1u << 2;
		std::atomic<std::uint32_t> g_flags{ 0 };

		void publish_flags( const plan& p )
		{
			std::uint32_t flags{};
			if ( p.postfx_off ) flags |= k_flag_postfx;
			if ( p.world_fx_off ) flags |= k_flag_world_fx;
			if ( p.no_decals ) flags |= k_flag_decals;
			g_flags.store( flags, std::memory_order_relaxed );
		}

		// ── convars (lado B) ────────────────────────────────────────────────

		// Flags do Source 2 (mesmos bits baixos do Source 1).
		constexpr std::uint64_t k_fcvar_replicated = 1ull << 13;
		constexpr std::uint64_t k_fcvar_cheat = 1ull << 14;

		// EConVarType (hl2sdk cs2): Bool, Int16, UInt16, Int32, UInt32, Int64,
		// UInt64, Float32, Float64, String... So os numericos sao aceitos.
		enum : std::int16_t
		{
			k_type_bool = 0, k_type_i16, k_type_u16, k_type_i32, k_type_u32,
			k_type_i64, k_type_u64, k_type_f32, k_type_f64
		};

		enum class rule : std::uint8_t
		{
			set,             // escreve o alvo (se ja nao estiver nele)
			lower,           // so se o valor atual for MAIOR que o alvo
			lower_or_unset   // idem, ou se atual <= 0 (= sem override / ilimitado)
		};

		enum class state : std::uint8_t { idle, ok, blocked, missing };

		struct cvar_slot
		{
			const char* name;
			rule how;

			c_convar* cvar{};
			std::uint8_t lookups{};
			std::int64_t next_lookup_ns{};

			bool applied{};
			double saved{};
			double written{};
			state status{ state::idle };
		};

		enum slot_index : std::size_t
		{
			s_3d_skybox, s_shadow_dist, s_particle_shadows, s_shadows,
			s_particle_detail, s_ragdoll_limit, s_ropes, s_ssao, s_count
		};

		// Nomes conferidos nas strings do client.dll/particles.dll instalados
		// (2026-10-06). Flags/tipo sao checados em runtime antes de qualquer
		// escrita: cheat/replicated nunca sao tocados.
		std::array<cvar_slot, s_count> g_slots{ {
			{ "r_draw3dskybox", rule::set },
			{ "csm_max_shadow_dist_override", rule::lower_or_unset },
			{ "r_particle_shadows", rule::set },
			{ "r_shadows", rule::set },
			{ "r_particle_max_detail_level", rule::lower },
			{ "cl_ragdoll_limit", rule::lower_or_unset },
			{ "r_drawropes", rule::set },
			{ "r_ssao", rule::set },
		} };

		std::atomic<int> g_count_ok{ 0 };
		std::atomic<int> g_count_blocked{ 0 };
		std::atomic<int> g_count_missing{ 0 };

		[[nodiscard]] std::uintptr_t cvar_address( const cvar_slot& slot )
		{
			return reinterpret_cast< std::uintptr_t >( slot.cvar );
		}

		[[nodiscard]] bool read_type( const cvar_slot& slot, std::int16_t& type )
		{
			const auto value = memory::safe_read<std::int16_t>( cvar_address( slot ) + offsetof( c_convar, m_type ) );
			if ( !value || *value < k_type_bool || *value > k_type_f64 )
			{
				return false;
			}
			type = *value;
			return true;
		}

		[[nodiscard]] bool read_value( const cvar_slot& slot, std::int16_t type, double& out )
		{
			const auto address = cvar_address( slot ) + offsetof( c_convar, m_value );
			const auto raw = memory::safe_read<std::uint64_t>( address );
			if ( !raw )
			{
				return false;
			}

			const auto bits = *raw;
			switch ( type )
			{
			case k_type_bool: out = ( bits & 0xFF ) ? 1.0 : 0.0; break;
			case k_type_i16: out = static_cast< std::int16_t >( bits & 0xFFFF ); break;
			case k_type_u16: out = static_cast< std::uint16_t >( bits & 0xFFFF ); break;
			case k_type_i32: out = static_cast< std::int32_t >( bits & 0xFFFFFFFF ); break;
			case k_type_u32: out = static_cast< std::uint32_t >( bits & 0xFFFFFFFF ); break;
			case k_type_i64: out = static_cast< double >( static_cast< std::int64_t >( bits ) ); break;
			case k_type_u64: out = static_cast< double >( bits ); break;
			case k_type_f32: out = std::bit_cast< float >( static_cast< std::uint32_t >( bits & 0xFFFFFFFF ) ); break;
			case k_type_f64: out = std::bit_cast< double >( bits ); break;
			default: return false;
			}
			return std::isfinite( out );
		}

		[[nodiscard]] bool write_value( const cvar_slot& slot, std::int16_t type, double value )
		{
			if ( !std::isfinite( value ) )
			{
				return false;
			}

			const auto address = cvar_address( slot ) + offsetof( c_convar, m_value );
			const auto rounded = std::round( value );
			switch ( type )
			{
			case k_type_bool: return memory::safe_write<bool>( address, value != 0.0 );
			case k_type_i16: return memory::safe_write<std::int16_t>( address, static_cast< std::int16_t >( std::clamp( rounded, -32768.0, 32767.0 ) ) );
			case k_type_u16: return memory::safe_write<std::uint16_t>( address, static_cast< std::uint16_t >( std::clamp( rounded, 0.0, 65535.0 ) ) );
			case k_type_i32: return memory::safe_write<std::int32_t>( address, static_cast< std::int32_t >( std::clamp( rounded, -2147483648.0, 2147483647.0 ) ) );
			case k_type_u32: return memory::safe_write<std::uint32_t>( address, static_cast< std::uint32_t >( std::clamp( rounded, 0.0, 4294967295.0 ) ) );
			case k_type_i64: return memory::safe_write<std::int64_t>( address, static_cast< std::int64_t >( rounded ) );
			case k_type_u64: return memory::safe_write<std::uint64_t>( address, static_cast< std::uint64_t >( std::max( rounded, 0.0 ) ) );
			case k_type_f32: return memory::safe_write<float>( address, static_cast< float >( value ) );
			case k_type_f64: return memory::safe_write<double>( address, value );
			default: return false;
			}
		}

		[[nodiscard]] bool same_value( double a, double b )
		{
			return std::fabs( a - b ) <= 0.0001 * std::max( 1.0, std::fabs( b ) );
		}

		// Procura sob demanda (so quando o convar e pedido): o find percorre a
		// lista inteira de convars, entao cacheia o ponteiro e, se nao achar,
		// tenta de novo a cada 5 s, no maximo 4 vezes.
		[[nodiscard]] bool resolve_slot( cvar_slot& slot, std::int64_t now )
		{
			if ( slot.cvar )
			{
				return true;
			}
			if ( slot.lookups >= 4 || now < slot.next_lookup_ns || !addresses::globals::cvar )
			{
				return false;
			}

			++slot.lookups;
			slot.next_lookup_ns = now + 5'000'000'000ll;
			slot.cvar = addresses::globals::cvar->find( fnv1a::runtime_hash( slot.name ) );
			if ( !slot.cvar )
			{
				logging::console::print( xs( "[perf] convar {} not found" ), slot.name );
			}
			return slot.cvar != nullptr;
		}

		// Devolve o valor original — so se ninguem mexeu desde a nossa escrita
		// (console do usuario, outra feature): nesse caso o valor dele fica.
		void release_slot( cvar_slot& slot )
		{
			if ( !slot.applied )
			{
				return;
			}
			slot.applied = false;

			std::int16_t type{};
			double current{};
			if ( slot.cvar && read_type( slot, type ) && read_value( slot, type, current ) && same_value( current, slot.written ) )
			{
				( void ) write_value( slot, type, slot.saved );
				logging::console::print( xs( "[perf] restored {} = {}" ), slot.name, slot.saved );
			}
		}

		[[nodiscard]] bool rule_allows( rule how, double reference, double target )
		{
			switch ( how )
			{
			case rule::set: return !same_value( reference, target );
			case rule::lower: return reference > target && !same_value( reference, target );
			case rule::lower_or_unset: return reference <= 0.0 || ( reference > target && !same_value( reference, target ) );
			}
			return false;
		}

		// has_target = false: o plano nao quer este convar (devolve se tocamos).
		void reconcile_slot( cvar_slot& slot, bool has_target, double target, std::int64_t now )
		{
			if ( !has_target )
			{
				release_slot( slot );
				slot.status = state::idle;
				return;
			}

			if ( !resolve_slot( slot, now ) )
			{
				slot.status = slot.lookups >= 4 ? state::missing : state::idle;
				return;
			}

			const auto flags = memory::safe_read<std::uint64_t>( cvar_address( slot ) + offsetof( c_convar, m_flags ) );
			std::int16_t type{};
			if ( !flags || ( *flags & ( k_fcvar_cheat | k_fcvar_replicated ) ) || !read_type( slot, type ) )
			{
				if ( slot.status != state::blocked )
				{
					logging::console::print( xs( "[perf] convar {} skipped (cheat/replicated/type)" ), slot.name );
				}
				release_slot( slot );
				slot.status = state::blocked;
				return;
			}

			double current{};
			if ( !read_value( slot, type, current ) )
			{
				slot.status = state::blocked;
				return;
			}

			if ( !slot.applied )
			{
				if ( !rule_allows( slot.how, current, target ) )
				{
					// Ja esta no alvo (ou mais leve que ele): nada a fazer.
					slot.status = state::ok;
					return;
				}
				if ( write_value( slot, type, target ) )
				{
					slot.saved = current;
					slot.written = target;
					slot.applied = true;
					slot.status = state::ok;
					logging::console::print( xs( "[perf] {} : {} -> {}" ), slot.name, current, target );
				}
				return;
			}

			// Alvo mudou (slider do custom): decide de novo contra o ORIGINAL.
			if ( !same_value( slot.written, target ) )
			{
				if ( !rule_allows( slot.how, slot.saved, target ) )
				{
					release_slot( slot );
					slot.status = state::ok;
					return;
				}
				if ( write_value( slot, type, target ) )
				{
					slot.written = target;
				}
				slot.status = state::ok;
				return;
			}

			// Mesmo alvo, valor andou (videocfg relido no load do mapa, etc.): reafirma.
			if ( !same_value( current, target ) )
			{
				( void ) write_value( slot, type, target );
			}
			slot.status = state::ok;
		}

		void publish_counts( )
		{
			int ok{}, blocked{}, missing{};
			for ( const auto& slot : g_slots )
			{
				ok += slot.status == state::ok;
				blocked += slot.status == state::blocked;
				missing += slot.status == state::missing;
			}
			g_count_ok.store( ok, std::memory_order_relaxed );
			g_count_blocked.store( blocked, std::memory_order_relaxed );
			g_count_missing.store( missing, std::memory_order_relaxed );
		}

		void reconcile_convars( const plan& p, std::int64_t now )
		{
			// "remove 3d skybox" das removals escreve o mesmo convar nas bordas
			// do toggle: com ela ligada, ela e a dona.
			const auto skybox_owned = settings::g_misc.m_removals.skybox_3d.value;

			reconcile_slot( g_slots[ s_3d_skybox ], p.no_3d_skybox && !skybox_owned, 0.0, now );
			reconcile_slot( g_slots[ s_shadow_dist ], p.shadow_distance > 0.0f, p.shadow_distance, now );
			reconcile_slot( g_slots[ s_particle_shadows ], p.shadow_distance > 0.0f, 0.0, now );
			reconcile_slot( g_slots[ s_shadows ], p.no_shadows, 0.0, now );
			reconcile_slot( g_slots[ s_particle_detail ], p.low_particles, 1.0, now );
			reconcile_slot( g_slots[ s_ragdoll_limit ], p.ragdoll_limit > 0, static_cast< double >( p.ragdoll_limit ), now );
			reconcile_slot( g_slots[ s_ropes ], p.cosmetic_off, 0.0, now );
			reconcile_slot( g_slots[ s_ssao ], p.cosmetic_off, 0.0, now );
			publish_counts( );
		}

		// ── windows (opt-in) ────────────────────────────────────────────────

		bool g_priority_applied{};
		DWORD g_priority_saved{};

		void apply_priority( bool want )
		{
			const auto process = GetCurrentProcess( );
			if ( want && !g_priority_applied )
			{
				const auto current = GetPriorityClass( process );
				// -high ja aplicado (ou realtime): nao mexe.
				if ( !current || current == HIGH_PRIORITY_CLASS || current == REALTIME_PRIORITY_CLASS )
				{
					return;
				}
				if ( SetPriorityClass( process, HIGH_PRIORITY_CLASS ) )
				{
					g_priority_saved = current;
					g_priority_applied = true;
					logging::console::print( xs( "[perf] process priority -> high" ) );
				}
			}
			else if ( !want && g_priority_applied )
			{
				g_priority_applied = false;
				if ( GetPriorityClass( process ) == HIGH_PRIORITY_CLASS && g_priority_saved )
				{
					( void ) SetPriorityClass( process, g_priority_saved );
					logging::console::print( xs( "[perf] process priority restored" ) );
				}
			}
		}

		using time_period_fn = UINT( WINAPI* )( UINT );
		bool g_timer_applied{};
		bool g_timer_resolved{};
		time_period_fn g_time_begin{};
		time_period_fn g_time_end{};

		void apply_timer( bool want )
		{
			if ( want == g_timer_applied )
			{
				return;
			}

			if ( !g_timer_resolved )
			{
				g_timer_resolved = true;
				const auto module = manual_resolver::ensure_loaded( L"winmm.dll" );
				if ( module )
				{
					g_time_begin = reinterpret_cast< time_period_fn >( manual_resolver::get_proc( module, "timeBeginPeriod" ) );
					g_time_end = reinterpret_cast< time_period_fn >( manual_resolver::get_proc( module, "timeEndPeriod" ) );
				}
			}
			if ( !g_time_begin || !g_time_end )
			{
				return;
			}

			// Sempre pareado: begin so uma vez, end so se o begin pegou.
			if ( want )
			{
				g_timer_applied = g_time_begin( 1 ) == 0 /* TIMERR_NOERROR */;
			}
			else
			{
				( void ) g_time_end( 1 );
				g_timer_applied = false;
			}
		}

		// ── tick do jogo ────────────────────────────────────────────────────

		std::int64_t g_next_reconcile_ns{};
		plan g_last_plan{};
		bool g_have_last_plan{};

		[[nodiscard]] bool same_plan( const plan& a, const plan& b )
		{
			return a.postfx_off == b.postfx_off && a.world_fx_off == b.world_fx_off
				&& a.no_3d_skybox == b.no_3d_skybox && a.no_decals == b.no_decals
				&& a.shadow_distance == b.shadow_distance && a.no_shadows == b.no_shadows
				&& a.low_particles == b.low_particles && a.ragdoll_limit == b.ragdoll_limit
				&& a.cosmetic_off == b.cosmetic_off && a.high_priority == b.high_priority
				&& a.timer_1ms == b.timer_1ms;
		}

		// ── stats (thread do Present) ───────────────────────────────────────

		constexpr std::size_t k_samples = 1024;
		constexpr std::int64_t k_stats_window_ns = 500'000'000ll;    // recalcula a cada 0,5 s
		constexpr double k_history_ms = 2000.0;                       // stats dos ultimos 2 s

		std::array<float, k_samples> g_frame_ms{};
		std::size_t g_frame_head{};
		std::size_t g_frame_count{};
		std::int64_t g_last_present_ns{};
		std::int64_t g_window_start_ns{};
		std::array<std::uint64_t, static_cast< std::size_t >( bucket::count )> g_window_cost{};
		std::uint32_t g_window_frames{};
		bool g_window_measured{};
		readout g_readout{};

		void compute_stats( )
		{
			readout r{};

			// Mais recentes primeiro, ate cobrir ~2 s.
			std::array<float, k_samples> recent{};
			std::size_t n{};
			double sum{};
			for ( std::size_t i = 0; i < g_frame_count && n < k_samples; ++i )
			{
				const auto index = ( g_frame_head + k_samples - 1 - i ) % k_samples;
				const auto ms = g_frame_ms[ index ];
				recent[ n++ ] = ms;
				sum += ms;
				if ( sum >= k_history_ms )
				{
					break;
				}
			}

			if ( n && sum > 0.0 )
			{
				r.valid = true;
				r.avg_ms = static_cast< float >( sum / static_cast< double >( n ) );
				r.fps = r.avg_ms > 0.0f ? 1000.0f / r.avg_ms : 0.0f;

				// 1% low = media dos 1% piores frames (no minimo 1).
				const auto worst_count = std::max<std::size_t>( 1, n / 100 );
				std::nth_element( recent.begin( ), recent.begin( ) + ( worst_count - 1 ), recent.begin( ) + n, std::greater<float>{ } );
				r.worst_ms = *std::max_element( recent.begin( ), recent.begin( ) + n );
				double worst_sum{};
				for ( std::size_t i = 0; i < worst_count; ++i )
				{
					worst_sum += recent[ i ];
				}
				const auto worst_avg = worst_sum / static_cast< double >( worst_count );
				r.low1_fps = worst_avg > 0.0 ? static_cast< float >( 1000.0 / worst_avg ) : 0.0f;
			}

			if ( g_window_measured && g_window_frames )
			{
				r.cost_valid = true;
				for ( std::size_t i = 0; i < g_window_cost.size( ); ++i )
				{
					r.cost_ms[ i ] = static_cast< float >( static_cast< double >( g_window_cost[ i ] ) / g_window_frames / 1'000'000.0 );
				}
			}

			r.convars_applied = g_count_ok.load( std::memory_order_relaxed );
			r.convars_blocked = g_count_blocked.load( std::memory_order_relaxed );
			r.convars_missing = g_count_missing.load( std::memory_order_relaxed );
			g_readout = r;
		}

	} // namespace

	bool postfx_disabled( ) noexcept
	{
		return ( g_flags.load( std::memory_order_relaxed ) & k_flag_postfx ) != 0;
	}

	bool world_fx_paused( ) noexcept
	{
		return ( g_flags.load( std::memory_order_relaxed ) & k_flag_world_fx ) != 0;
	}

	bool decals_disabled( ) noexcept
	{
		return ( g_flags.load( std::memory_order_relaxed ) & k_flag_decals ) != 0;
	}

	void on_present_begin( )
	{
		const auto now = detail::now_ns( );
		const auto& cfg = settings::g_misc.m_performance;

		// O postfx roda logo depois, nesta mesma thread: flag fresca.
		publish_flags( resolve_plan( ) );

		const auto measuring = cfg.show_cost.value;
		const auto was_measuring = detail::g_measuring.exchange( measuring, std::memory_order_relaxed );

		if ( g_last_present_ns )
		{
			const auto ms = static_cast< double >( now - g_last_present_ns ) / 1'000'000.0;
			// > 0,5 s = pausa (alt-tab, load): fora das stats.
			if ( ms > 0.0 && ms < 500.0 )
			{
				g_frame_ms[ g_frame_head ] = static_cast< float >( ms );
				g_frame_head = ( g_frame_head + 1 ) % k_samples;
				g_frame_count = std::min( g_frame_count + 1, k_samples );
			}
		}
		g_last_present_ns = now;

		// Custos acumulados desde o Present anterior = um frame.
		for ( std::size_t i = 0; i < g_window_cost.size( ); ++i )
		{
			g_window_cost[ i ] += detail::g_cost_ns[ i ].exchange( 0, std::memory_order_relaxed );
		}
		if ( was_measuring )
		{
			++g_window_frames;
			g_window_measured = true;
		}

		if ( !g_window_start_ns )
		{
			g_window_start_ns = now;
		}
		if ( now - g_window_start_ns >= k_stats_window_ns )
		{
			compute_stats( );
			g_window_start_ns = now;
			g_window_cost = {};
			g_window_frames = 0;
			g_window_measured = false;
		}
	}

	void on_frame_stage( )
	{
		const auto p = resolve_plan( );
		publish_flags( p );

		const auto now = detail::now_ns( );
		const auto changed = !g_have_last_plan || !same_plan( p, g_last_plan );
		if ( !changed && now < g_next_reconcile_ns )
		{
			return;
		}
		g_last_plan = p;
		g_have_last_plan = true;
		g_next_reconcile_ns = now + 250'000'000ll;

		reconcile_convars( p, now );
		apply_priority( p.high_priority );
		apply_timer( p.timer_1ms );
	}

	void on_render( xdraw::draw_list& draw_list )
	{
		if ( !settings::g_misc.m_performance.overlay.value )
		{
			return;
		}

		const auto& r = g_readout;
		char line[ 192 ]{};
		if ( !r.valid )
		{
			std::snprintf( line, sizeof( line ), "perf: measuring..." );
		}
		else if ( r.cost_valid )
		{
			float total{};
			for ( const auto ms : r.cost_ms ) total += ms;
			std::snprintf( line, sizeof( line ), "%.0f fps  %.2f ms  1%% low %.0f  amphs %.2f ms",
				r.fps, r.avg_ms, r.low1_fps, total );
		}
		else
		{
			std::snprintf( line, sizeof( line ), "%.0f fps  %.2f ms  1%% low %.0f", r.fps, r.avg_ms, r.low1_fps );
		}

		const auto size = xdraw::measure_text( line );
		constexpr float x = 10.0f;
		constexpr float y = 10.0f;
		constexpr float pad_x = 7.0f;
		constexpr float pad_y = 4.0f;
		draw_list.rect_filled( x, y, std::floor( size.first + pad_x * 2.0f ), std::floor( size.second + pad_y * 2.0f ),
			xdraw::color{ 12, 14, 20, 170 }, xdraw::corner_radius{ 4.0f } );
		draw_list.text( x + pad_x, y + pad_y, line, xdraw::color{ 228, 229, 236, 240 }, xdraw::text_style::shadowed );
	}

	void shutdown( )
	{
		g_flags.store( 0, std::memory_order_relaxed );
		detail::g_measuring.store( false, std::memory_order_relaxed );
		for ( auto& slot : g_slots )
		{
			release_slot( slot );
			slot.status = state::idle;
		}
		publish_counts( );
		apply_priority( false );
		apply_timer( false );
		g_have_last_plan = false;
	}

	readout get_readout( )
	{
		return g_readout;
	}

	void seed_toggles_from_preset( int preset_index )
	{
		if ( preset_index != balanced && preset_index != max_fps )
		{
			return;
		}

		const auto p = preset_plan( preset_index );
		auto& cfg = settings::g_misc.m_performance;
		const auto put = [ ]( xui::setting& s, bool v ) { s.value = v; s.armed = v; };
		put( cfg.postfx_off, p.postfx_off );
		put( cfg.world_fx_off, p.world_fx_off );
		put( cfg.no_3d_skybox, p.no_3d_skybox );
		put( cfg.no_decals, p.no_decals );
		put( cfg.reduce_shadows, p.shadow_distance > 0.0f );
		if ( p.shadow_distance > 0.0f ) cfg.shadow_distance.value = p.shadow_distance;
		put( cfg.no_shadows, p.no_shadows );
		put( cfg.low_particles, p.low_particles );
		put( cfg.fewer_ragdolls, p.ragdoll_limit > 0 );
		if ( p.ragdoll_limit > 0 ) cfg.ragdoll_limit.value = p.ragdoll_limit;
		put( cfg.cosmetic_off, p.cosmetic_off );
	}

	bool toggles_match_preset( int preset_index )
	{
		if ( preset_index != balanced && preset_index != max_fps )
		{
			return true;
		}

		const auto p = preset_plan( preset_index );
		const auto& cfg = settings::g_misc.m_performance;
		return cfg.postfx_off.value == p.postfx_off
			&& cfg.world_fx_off.value == p.world_fx_off
			&& cfg.no_3d_skybox.value == p.no_3d_skybox
			&& cfg.no_decals.value == p.no_decals
			&& cfg.reduce_shadows.value == ( p.shadow_distance > 0.0f )
			&& ( p.shadow_distance <= 0.0f || cfg.shadow_distance.value == p.shadow_distance )
			&& cfg.no_shadows.value == p.no_shadows
			&& cfg.low_particles.value == p.low_particles
			&& cfg.fewer_ragdolls.value == ( p.ragdoll_limit > 0 )
			&& ( p.ragdoll_limit <= 0 || cfg.ragdoll_limit.value == p.ragdoll_limit )
			&& cfg.cosmetic_off.value == p.cosmetic_off;
	}

} // namespace features::misc::performance
