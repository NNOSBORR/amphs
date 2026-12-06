#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/addresses/interfaces.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

#include "../frost.hpp"

// Frost nativo do CS2. Desenho geral e RE em frost.hpp.
//
// Regras: sem thread_local, sem excecao C++; todo estado no
// namespace anonimo, zero-inicializado. So c_convar* fica guardado (registro
// estatico do client.dll, vive o processo inteiro).

namespace features::world::frost {

	namespace {

		// EConVarType (hl2sdk cs2)
		constexpr std::int16_t k_type_i32 = 3;
		constexpr std::int16_t k_type_f32 = 7;

		enum slot_id : std::size_t { s_force, s_grow, s_melt, s_indoor, s_count };

		struct slot
		{
			std::int16_t type{};   // tipo esperado; outro = layout mudou, nao toca
			bool applied{};
			double saved{};
			double written{};
		};

		std::array<slot, s_count> g_slots{ {
			{ k_type_i32 },
			{ k_type_f32 },
			{ k_type_f32 },
			{ k_type_f32 },
		} };

		bool g_active{};                       // thread do jogo
		bool g_logged_missing{};               // thread do jogo
		std::atomic<bool> g_sky_open{ false }; // lido no hook do teste de ceu

		// Um call site por nome: o CONVAR( ) cacheia por call site.
		[[nodiscard]] c_convar* find( std::size_t id )
		{
			if ( !addresses::globals::cvar ) return nullptr;
			switch ( id )
			{
			case s_force: return CONVAR( "r_csgo_frost_force" );
			case s_grow: return CONVAR( "r_csgo_frost_grow_time" );
			case s_melt: return CONVAR( "r_csgo_frost_melt_time" );
			case s_indoor: return CONVAR( "r_csgo_frost_indoor_distance" );
			default: return nullptr;
			}
		}

		// Endereco do valor, so com o tipo conferido.
		[[nodiscard]] std::uintptr_t value_address( std::size_t id )
		{
			const auto cvar = reinterpret_cast< std::uintptr_t >( find( id ) );
			if ( !cvar ) return 0;
			const auto type = memory::safe_read<std::int16_t>( cvar + offsetof( c_convar, m_type ) );
			if ( !type || *type != g_slots[ id ].type ) return 0;
			return cvar + offsetof( c_convar, m_value );
		}

		[[nodiscard]] bool read( std::size_t id, std::uintptr_t address, double& out )
		{
			if ( g_slots[ id ].type == k_type_i32 )
			{
				const auto v = memory::safe_read<std::int32_t>( address );
				if ( !v ) return false;
				out = *v;
				return true;
			}
			const auto v = memory::safe_read<float>( address );
			if ( !v || !std::isfinite( *v ) ) return false;
			out = *v;
			return true;
		}

		bool write( std::size_t id, std::uintptr_t address, double value )
		{
			if ( g_slots[ id ].type == k_type_i32 )
				return memory::safe_write<std::int32_t>( address, static_cast< std::int32_t >( std::lround( value ) ) );
			return memory::safe_write<float>( address, static_cast< float >( value ) );
		}

		[[nodiscard]] bool same( double a, double b )
		{
			return std::fabs( a - b ) <= 0.0001 * std::max( 1.0, std::fabs( b ) );
		}

		// O jogo le o valor direto do convar a cada update da entidade: escrever
		// no m_value basta (sem callback). Original guardado na 1a escrita.
		[[nodiscard]] bool apply( std::size_t id, double target )
		{
			const auto address = value_address( id );
			double current{};
			if ( !address || !read( id, address, current ) ) return false;
			auto& s = g_slots[ id ];
			if ( !s.applied )
			{
				s.saved = current;
				s.applied = true;
			}
			if ( !same( current, target ) && !write( id, address, target ) ) return false;
			s.written = target;
			return true;
		}

		// Devolve o original — so se o valor ainda e o nosso (console do usuario
		// ou o proprio jogo mexeu depois: fica o deles).
		void release( std::size_t id )
		{
			auto& s = g_slots[ id ];
			if ( !s.applied ) return;
			s.applied = false;
			const auto address = value_address( id );
			double current{};
			if ( address && read( id, address, current ) && same( current, s.written ) )
				( void ) write( id, address, s.saved );
		}

		[[nodiscard]] double seconds( float value, float fallback, float lo, float hi )
		{
			return std::clamp( std::isfinite( value ) ? value : fallback, lo, hi );
		}

		// ── geada por MUNDO (CS2 1.41.9.8+, sem as convars) ──────────────────
		// O spawn do CMapInfo chama WorldRendererMgr->SetFrostEnabled( world,
		// m_bFrostEnabled ). A atualizacao da geada (client sub_C904E0) so roda
		// se IsFrostEnabled( world ). Ligamos o mundo atual nos mesmos moldes e
		// devolvemos o padrao do mapa ao desligar.
		constexpr std::uintptr_t k_set_frost = 0x1C8;      // vfunc 57: ( world, bool )
		constexpr std::uintptr_t k_is_frost = 0x1D0;       // vfunc 58: ( world ) -> bool
		constexpr std::uintptr_t k_identity = 0x10;        // C_BaseEntity::m_pEntity
		constexpr std::uintptr_t k_identity_group = 0x38;  // spawn group que o resolver usa

		struct world_api
		{
			bool tried{};
			bool ok{};
			std::uintptr_t mgr_slot{};       // &WorldRendererMgr* (global do client)
			std::uintptr_t resolver_slot{};  // &resolver (global do client)
			std::uintptr_t resolve{};        // world = resolve( resolver, group )
		};
		world_api g_api{};                   // thread do jogo
		std::uintptr_t g_world{};            // mundo em que mexemos
		bool g_world_default{};              // IsFrostEnabled antes de nos
		bool g_world_applied{};

		[[nodiscard]] std::uintptr_t rip_target( std::uintptr_t disp_at, std::uintptr_t next )
		{
			const auto disp = memory::safe_read<std::int32_t>( disp_at );
			return disp ? static_cast< std::uintptr_t >( static_cast< std::intptr_t >( next ) + *disp ) : 0;
		}

		[[nodiscard]] bool resolve_api( )
		{
			if ( g_api.tried ) return g_api.ok;
			g_api.tried = true;
			const auto site = PATTERN( patterns::frost_world_setter );
			if ( !site )
			{
				diag::writef( diag::level::warning, "[frost] frost_world_setter pattern not found: frost unavailable" );
				return false;
			}
			// Ver patterns.cpp: mov rax,[rip+d] @+0; mov rcx,[rip+d] @+0x1F; call rel @+0x26.
			g_api.mgr_slot = rip_target( site + 0x03, site + 0x07 );
			g_api.resolver_slot = rip_target( site + 0x22, site + 0x26 );
			g_api.resolve = rip_target( site + 0x27, site + 0x2B );
			g_api.ok = g_api.mgr_slot && g_api.resolver_slot && g_api.resolve;
			const auto client = memory::get_module_base( "client.dll" );
			diag::writef( diag::level::info, "[frost] world api: mgr=client+0x%llX resolver=client+0x%llX resolve=client+0x%llX%s",
				static_cast< unsigned long long >( g_api.mgr_slot - client ), static_cast< unsigned long long >( g_api.resolver_slot - client ),
				static_cast< unsigned long long >( g_api.resolve - client ), g_api.ok ? "" : " (INVALID)" );
			return g_api.ok;
		}

		// Interface + funcao da vtable, validados. 0 = indisponivel.
		[[nodiscard]] std::uintptr_t mgr_function( std::uintptr_t& mgr, std::uintptr_t offset )
		{
			const auto self = memory::safe_read<std::uintptr_t>( g_api.mgr_slot );
			if ( !self || !*self ) return 0;
			const auto vtable = memory::safe_read<std::uintptr_t>( *self );
			if ( !vtable || !*vtable ) return 0;
			const auto fn = memory::safe_read<std::uintptr_t>( *vtable + offset );
			if ( !fn || !*fn ) return 0;
			mgr = *self;
			return *fn;
		}

		// Mundo do pawn local (o mesmo que a atualizacao da geada usa). 0 = sem jogo.
		[[nodiscard]] std::uintptr_t current_world( )
		{
			if ( !resolve_api( ) ) return 0;
			const auto pawn = systems::g_local.get( ).view_pawn( );
			if ( !pawn ) return 0;
			const auto identity = memory::safe_read<std::uintptr_t>( pawn + k_identity );
			if ( !identity || !*identity ) return 0;
			const auto group = memory::safe_read<std::int32_t>( *identity + k_identity_group );
			const auto resolver = memory::safe_read<std::uintptr_t>( g_api.resolver_slot );
			if ( !group || !resolver || !*resolver ) return 0;
			return memory::call<std::uintptr_t>( g_api.resolve, *resolver, *group );
		}

		[[nodiscard]] bool world_frost( std::uintptr_t world, bool& out )
		{
			std::uintptr_t mgr{};
			const auto fn = mgr_function( mgr, k_is_frost );
			if ( !fn ) return false;
			out = memory::call<bool>( fn, mgr, world );
			return true;
		}

		bool set_world_frost( std::uintptr_t world, bool enabled )
		{
			std::uintptr_t mgr{};
			const auto fn = mgr_function( mgr, k_set_frost );
			if ( !fn ) return false;
			memory::call<void>( fn, mgr, world, enabled );
			return true;
		}

		// So devolve se o mundo ainda e o atual (mapa trocado = mundo velho morto).
		void release_world( )
		{
			if ( !g_world_applied ) return;
			g_world_applied = false;
			if ( !g_world_default && g_world && current_world( ) == g_world )
				( void ) set_world_frost( g_world, false );
		}

		void release_all( )
		{
			for ( std::size_t id = 0; id < s_count; ++id ) release( id );
			release_world( );
			g_sky_open.store( false, std::memory_order_relaxed );
		}

		// Liga a geada no mundo atual. false = sem pawn/mundo ou API quebrada.
		[[nodiscard]] bool apply_world( )
		{
			const auto world = current_world( );
			if ( !world ) return false;
			if ( world != g_world || !g_world_applied )
			{
				bool enabled{};
				if ( !world_frost( world, enabled ) ) return false;
				g_world = world;
				g_world_default = enabled;
				g_world_applied = true;
				diag::writef( diag::level::info, "[frost] world %p: map default frost=%d -> forcing on",
					reinterpret_cast< void* >( world ), enabled ? 1 : 0 );
			}
			// Todo tick: o CMapInfo pode respawnar (round/reload) e regravar o padrao.
			bool enabled{};
			if ( world_frost( world, enabled ) && !enabled ) ( void ) set_world_frost( world, true );
			return true;
		}

	} // namespace

	void on_frame_stage( )
	{
		const auto& w = settings::g_world.m_weather;
		if ( !w.frost.value )
		{
			if ( g_active )
			{
				release_all( );
				g_active = false;
				diag::writef( diag::level::info, "[frost] off (map default restored)" );
			}
			return;
		}

		// Build antigo (11-11..11-16): convar r_csgo_frost_force. Desde 11-17 o
		// convar nao existe e a geada liga pelo mundo.
		const bool by_convar = apply( s_force, 1.0 );
		const bool by_world = !by_convar && apply_world( );
		if ( !by_convar && !by_world )
		{
			if ( !g_logged_missing && addresses::globals::cvar && g_api.tried && !g_api.ok )
			{
				g_logged_missing = true;
				diag::writef( diag::level::warning, "[frost] no r_csgo_frost_force and no world api: frost unavailable in this game build" );
			}
			return;
		}

		// Tempos: so existem como convar no build antigo (no novo sao fixos no jogo).
		( void ) apply( s_grow, seconds( w.frost_grow_time.value, 4.0f, 0.1f, 60.0f ) );
		( void ) apply( s_melt, seconds( w.frost_melt_time.value, 10.0f, 0.1f, 120.0f ) );

		// keep indoors: o hook do teste de ceu responde "aberto"; no build antigo,
		// se o hook nao instalou, a distancia gigante segura a geada.
		const bool indoors = w.frost_indoors.value;
		if ( indoors ) ( void ) apply( s_indoor, 1.0e7 );
		else release( s_indoor );
		g_sky_open.store( indoors, std::memory_order_relaxed );

		if ( !g_active )
		{
			g_active = true;
			diag::writef( diag::level::info, "[frost] on via %s: indoors=%d", by_convar ? "convar r_csgo_frost_force" : "WorldRendererMgr::SetFrostEnabled",
				indoors ? 1 : 0 );
		}
	}

	void shutdown( )
	{
		release_all( );
		g_active = false;
	}

	bool force_sky_open( )
	{
		return g_sky_open.load( std::memory_order_relaxed );
	}

} // namespace features::world::frost
