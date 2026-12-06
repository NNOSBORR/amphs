#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/features/changer/anim_overrides.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>

#include <fstream>

namespace features::changer::anim_overrides {

	namespace {

		// CBufferString inline: mesmo layout do precache/lookup do paintkit_colors
		struct resource_buffer
		{
			std::uint32_t length{};
			std::uint32_t flags{ 0xc00000c8 };
			union { std::uintptr_t ptr; std::uint8_t data[ 0xc8 ]; };
			std::uintptr_t unknown{};
			std::uintptr_t type{};
		};

		// Tipo = extensao crua em ate 8 bytes ("vtex" -> 'xetv', "vnmclip\0").
		// Os imediatos "vnmclip\0"/"vnmgraph" aparecem no animationsystem.dll.
		[[nodiscard]] std::uintptr_t type_for( std::string_view path )
		{
			const auto dot = path.rfind( '.' );
			if ( dot == std::string_view::npos ) return 0;
			const auto ext = path.substr( dot + 1 );
			std::uintptr_t type{};
			std::memcpy( &type, ext.data( ), std::min<std::size_t>( ext.size( ), sizeof( type ) ) );
			return type;
		}

		// binding do recurso (0 = resource system nao conhece). precache = carrega antes.
		[[nodiscard]] std::uintptr_t binding_for( const std::string& path, bool precache )
		{
			const auto init_path = PATTERN( patterns::init_particle_path_buffer );
			const auto precache_fn = PATTERN( patterns::resource_system_precache );
			if ( !init_path || !precache_fn || !addresses::globals::resource_system ) return 0;

			if ( precache )
			{
				resource_buffer buffer{};
				memory::call<void>( init_path, &buffer, path.c_str( ) );
				buffer.type = type_for( path );
				memory::call<void>( precache_fn, addresses::globals::resource_system, &buffer, "" );
			}

			resource_buffer lookup{};
			memory::call<void>( init_path, &lookup, path.c_str( ) );
			lookup.type = type_for( path );
			return memory::call_vfunc<std::uintptr_t>( addresses::globals::resource_system, 79, &lookup, 0ll );
		}

		[[nodiscard]] std::uintptr_t data_of( std::uintptr_t binding )
		{
			return binding ? memory::safe_read<std::uintptr_t>( binding ).value_or( 0 ) : 0;
		}

		struct swap
		{
			std::string from{};
			std::string to{};
			std::uintptr_t binding{};  // binding STOCK (o que o grafo usa)
			std::uintptr_t original{}; // dado stock antes da troca
			std::uintptr_t replaced{}; // dado que escrevemos
		};

		// Linha do arquivo. def >= 0: so vale enquanto o custom model escolhido
		// pra esse def for `model` (secao "[7 weapons/.../prelude.vmdl]") — o
		// conjunto de anims troca sozinho quando o modelo muda no menu.
		struct entry
		{
			std::string from{};
			std::string to{};
			int def{ -1 };
			std::string model{};
		};

		std::vector<entry> g_entries{};
		std::vector<std::pair<std::string, std::string>> g_pairs{};
		std::vector<swap> g_swaps{};
		std::filesystem::file_time_type g_mtime{};
		bool g_file_seen{};
		bool g_applied{};
		bool g_diag_done{};
		std::uint64_t g_next_check{};

		[[nodiscard]] std::filesystem::path config_path( )
		{
			wchar_t app[ MAX_PATH ]{};
			const auto n = GetEnvironmentVariableW( L"APPDATA", app, MAX_PATH );
			if ( !n || n >= MAX_PATH ) return {};
			return std::filesystem::path{ app } / L"amphs.club" / L"anim_overrides.txt";
		}

		[[nodiscard]] std::string trim( std::string s )
		{
			const auto b = s.find_first_not_of( " \t\r\n\"" );
			const auto e = s.find_last_not_of( " \t\r\n\"" );
			if ( b == std::string::npos ) return {};
			s = s.substr( b, e - b + 1 );
			std::replace( s.begin( ), s.end( ), '\\', '/' );
			// aceita colar com _c no fim (nome do arquivo no disco/VPK)
			if ( s.size( ) > 2 && s.ends_with( "_c" ) ) s.resize( s.size( ) - 2 );
			return s;
		}

		[[nodiscard]] std::string norm_model( std::string s )
		{
			s = trim( std::move( s ) );
			for ( auto& c : s ) c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
			return s;
		}

		void read_entries( const std::filesystem::path& file )
		{
			g_entries.clear( );
			std::ifstream in{ file };
			std::string line{};
			int def{ -1 };
			std::string model{};
			while ( std::getline( in, line ) && g_entries.size( ) < 512 )
			{
				if ( const auto hash = line.find( '#' ); hash != std::string::npos ) line.resize( hash );
				const auto ob = line.find( '[' );
				const auto cb = line.find( ']' );
				if ( ob != std::string::npos && cb != std::string::npos && cb > ob )
				{
					// "[7 weapons/x.vmdl]" = so com esse modelo no def 7; "[]" = sempre
					const auto inner = line.substr( ob + 1, cb - ob - 1 );
					const auto sp = inner.find( ' ' );
					def = -1;
					model.clear( );
					if ( sp != std::string::npos )
					{
						def = std::atoi( inner.substr( 0, sp ).c_str( ) );
						model = norm_model( inner.substr( sp + 1 ) );
					}
					continue;
				}
				const auto eq = line.find( '=' );
				if ( eq == std::string::npos ) continue;
				auto from = trim( line.substr( 0, eq ) );
				auto to = trim( line.substr( eq + 1 ) );
				if ( from.empty( ) || to.empty( ) || from == to ) continue;
				if ( type_for( from ) != type_for( to ) )
				{
					logging::console::print( xs( "[anim-override] tipos diferentes, ignorado: {} = {}\n" ), from, to );
					continue;
				}
				g_entries.push_back( { std::move( from ), std::move( to ), def, model } );
			}
		}

		// pares valendo agora (globais + secoes do modelo escolhido no menu)
		[[nodiscard]] std::vector<std::pair<std::string, std::string>> active_pairs( )
		{
			std::vector<std::pair<std::string, std::string>> out{};
			std::unordered_map<int, std::string> chosen{};
			for ( const auto& e : g_entries )
			{
				if ( e.def >= 0 )
				{
					auto it = chosen.find( e.def );
					if ( it == chosen.end( ) )
					{
						it = chosen.emplace( e.def, norm_model( weapon_models::desired_for( static_cast< std::int16_t >( e.def ) ) ) ).first;
					}
					if ( it->second != e.model ) continue;
				}
				out.emplace_back( e.from, e.to );
			}
			return out;
		}

		void restore_all( )
		{
			for ( auto it = g_swaps.rbegin( ); it != g_swaps.rend( ); ++it )
			{
				// so devolve se o binding ainda tem o NOSSO dado (o jogo pode ter
				// recarregado o recurso por conta propria)
				if ( data_of( it->binding ) == it->replaced )
				{
					( void )memory::safe_write<std::uintptr_t>( it->binding, it->original );
				}
			}
			if ( !g_swaps.empty( ) ) logging::console::print( xs( "[anim-override] restaurados {}\n" ), g_swaps.size( ) );
			g_swaps.clear( );
			g_applied = false;
		}

		void apply_all( )
		{
			g_applied = true;
			for ( const auto& [from, to] : g_pairs )
			{
				const auto stock = binding_for( from, true );
				const auto custom = binding_for( to, true );
				const auto stock_data = data_of( stock );
				const auto custom_data = data_of( custom );

				const auto ok = stock && custom && stock_data && custom_data && stock != custom;
				logging::console::print( xs( "[anim-override] {} -> {} | type={:#x} stock bind={:#x} data={:#x} | novo bind={:#x} data={:#x} | {}\n" ),
					from, to, type_for( from ), stock, stock_data, custom, custom_data, ok ? "TROCADO" : "FALHOU" );
				if ( !ok ) continue;

				// mesmo binding ja trocado por um par anterior: mantem o original de verdade
				auto original = stock_data;
				for ( const auto& s : g_swaps )
				{
					if ( s.binding == stock ) original = s.original;
				}

				if ( !memory::safe_write<std::uintptr_t>( stock, custom_data ) ) continue;
				g_swaps.push_back( { from, to, stock, original, custom_data } );
			}
		}

		// Uma vez por mapa: confirma onde o grafo de primeira pessoa roda e se o
		// lookup acha o binding do viewmodel.vnmgraph (valida o tipo de 8 bytes).
		void diagnose( std::uintptr_t pawn )
		{
			g_diag_done = true;

			const auto graph_bind = binding_for( "animation/graphs/viewmodel/viewmodel.vnmgraph", false );
			logging::console::print( xs( "[anim-override] diag lookup viewmodel.vnmgraph bind={:#x} data={:#x}\n" ), graph_bind, data_of( graph_bind ) );

			const auto arms_handle = memory::safe_read<std::uint32_t>( pawn + SCHEMA( "C_CSPlayerPawn", "m_hHudModelArms"_hash ) ).value_or( 0 );
			const auto arms = arms_handle ? systems::g_entities.lookup( arms_handle ) : 0;
			const auto body = arms ? memory::safe_read<std::uintptr_t>( arms + SCHEMA( "C_BaseEntity", "m_CBodyComponent"_hash ) ).value_or( 0 ) : 0;

			auto controller_off = SCHEMA( "CBodyComponentBaseAnimGraph", "m_animationController"_hash );
			auto def_off = SCHEMA( "CBaseAnimGraphController", "m_hGraphDefinitionAG2"_hash );
			auto inst_off = SCHEMA( "CBaseAnimGraphController", "m_pGraphInstanceAG2"_hash );
			logging::console::print( xs( "[anim-override] diag schema controller={:#x} def={:#x} inst={:#x}\n" ), controller_off, def_off, inst_off );
			// dump cs2-dumper 2026-10-06 se o schema nao achar
			if ( !controller_off ) controller_off = 0x510;
			if ( !def_off ) def_off = 0x370;
			if ( !inst_off ) inst_off = 0x448;

			if ( !body )
			{
				logging::console::print( xs( "[anim-override] diag arms={:#x} sem body component\n" ), arms );
				return;
			}

			const auto controller = body + controller_off;
			const auto def_handle = memory::safe_read<std::uintptr_t>( controller + def_off ).value_or( 0 );
			const auto instance = memory::safe_read<std::uintptr_t>( controller + inst_off ).value_or( 0 );
			logging::console::print( xs( "[anim-override] diag arms={:#x} body={:#x} graph handle={:#x} (data={:#x}) instance={:#x} | handle==viewmodel.vnmgraph? {}\n" ),
				arms, body, def_handle, data_of( def_handle ), instance, def_handle && def_handle == graph_bind );
		}

	} // namespace

	void on_frame_stage_notify( )
	{
		if ( systems::g_local.is_in_cinematic( ) ) return;
		const auto local = systems::g_local.get( );
		if ( !local.is_alive || !local.pawn ) return;

		if ( !g_diag_done ) diagnose( local.pawn );

		const auto now = GetTickCount64( );
		if ( now < g_next_check ) return;
		g_next_check = now + 1000;

		const auto file = config_path( );
		std::error_code ec{};
		const auto exists = !file.empty( ) && std::filesystem::exists( file, ec );
		const auto mtime = exists ? std::filesystem::last_write_time( file, ec ) : std::filesystem::file_time_type{};

		if ( exists != g_file_seen || mtime != g_mtime )
		{
			g_file_seen = exists;
			g_mtime = mtime;
			g_entries.clear( );
			if ( exists ) read_entries( file );
			logging::console::print( xs( "[anim-override] arquivo {}: {} linhas\n" ), exists ? "lido" : "ausente", g_entries.size( ) );
		}

		// modelo trocado no menu (ou arquivo mudou): desfaz e aplica o conjunto novo
		auto wanted = active_pairs( );
		if ( wanted != g_pairs )
		{
			restore_all( );
			g_pairs = std::move( wanted );
			logging::console::print( xs( "[anim-override] conjunto ativo: {} pares\n" ), g_pairs.size( ) );
		}

		if ( !g_applied && !g_pairs.empty( ) ) apply_all( );
	}

	void on_level_shutdown( )
	{
		restore_all( );
		g_diag_done = false;
		// reaplica no proximo mapa (o arquivo nao mudou, mas os recursos sim)
		g_next_check = 0;
	}

} // namespace features::changer::anim_overrides
