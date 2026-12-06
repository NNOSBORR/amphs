#include <pch/pch.hpp>
#include <core/features/changer/bomb_code.hpp>
#include <core/features/changer/bomb_code_atlas.hpp>
#include <core/features/changer/changer.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/game_path.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/threadpool/threadpool.hpp>

// Troca da textura (mesma tecnica do HE explosion color, grenade_colors.cpp):
// binding+0 = data do recurso. O binding STOCK do atlas passa a apontar pro data
// da nossa copia (vtex_c gerado em csgo/materials/amphs_c4/), que fica viva com
// _InterlockedIncrement(binding+0x20). Restaurado no off, troca de codigo,
// level shutdown e unload — nunca deixar o stock apontando pra copia quando o
// resource system pode purgar qualquer um dos dois.

namespace features::changer::bomb_code {
	namespace {
		constexpr const char* k_stock_prefix{ "weapons/models/c4/materials/c4_digits_psd_" };
		constexpr const char* k_output_dir{ "materials/amphs_c4" };
		constexpr std::size_t k_rs_status_index{ 0x198 / 8 }; // 3 = carregado
		constexpr std::size_t k_rs_binding_index{ 0x278 / 8 }; // FindOrRegister
		constexpr int k_rs_loaded{ 3 };
		constexpr std::uintptr_t k_binding_refcount{ 0x20 };
		constexpr auto k_poll = std::chrono::milliseconds( 500 );

		struct resource_buffer
		{
			std::uint32_t length{};
			std::uint32_t flags{ 0xc00000c8 };
			union { std::uintptr_t ptr; std::uint8_t data[ 0xc8 ]; };
			std::uintptr_t unknown{};
			std::uintptr_t type{};
		};

		// ── estado do worker (mutex) ────────────────────────────────────────
		std::mutex g_mutex{};
		std::string g_job_code{};      // codigo sendo gerado / ultimo gerado
		std::string g_ready_code{};    // codigo cujo arquivo esta pronto
		std::string g_ready_texture{}; // "materials/amphs_c4/<..>.vtex"
		std::string g_stock_texture{}; // "weapons/models/c4/materials/c4_digits_psd_<hash>.vtex"
		std::string g_status{};
		bool g_worker_busy{};
		bool g_failed{};               // layout do atlas inesperado: nao tenta de novo
		std::chrono::steady_clock::time_point g_retry_at{}; // erro transitorio (pak01/disco)
		std::atomic_bool g_cleaned{ false };

		// ── estado da troca (so thread do jogo) ─────────────────────────────
		std::string g_applied_code{};
		std::uintptr_t g_stock_binding{};
		std::uintptr_t g_stock_data{};   // data original do stock
		std::uintptr_t g_copy_binding{}; // copia com ref nossa
		std::uintptr_t g_copy_data{};
		std::string g_copy_code{};
		bool g_faulted{};
		std::chrono::steady_clock::time_point g_next_poll{};

		void set_status( std::string text )
		{
			std::lock_guard lock{ g_mutex };
			g_status = std::move( text );
		}

		template <typename... A>
		bool invoke( std::uintptr_t address, A... args )
		{
			if ( !address ) return false;
			__try { memory::call<void>( address, args... ); return true; }
			__except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
		}

		bool query( resource_buffer* buffer, int& status, std::uintptr_t& binding )
		{
			__try
			{
				status = memory::call_vfunc<int>( addresses::globals::resource_system, k_rs_status_index, buffer );
				binding = status ? memory::call_vfunc<std::uintptr_t>( addresses::globals::resource_system, k_rs_binding_index, buffer, 0 ) : 0;
				return true;
			}
			__except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
		}

		bool add_ref( std::uintptr_t binding )
		{
			__try { _InterlockedIncrement( reinterpret_cast< volatile long* >( binding + k_binding_refcount ) ); return true; }
			__except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
		}

		void release_ref( std::uintptr_t binding )
		{
			__try { _InterlockedDecrement( reinterpret_cast< volatile long* >( binding + k_binding_refcount ) ); }
			__except ( EXCEPTION_EXECUTE_HANDLER ) { }
		}

		[[nodiscard]] bool fill_buffer( resource_buffer& buffer, const std::string& path )
		{
			const auto init = PATTERN( patterns::init_particle_path_buffer );
			if ( !init || !invoke( init, &buffer, path.c_str( ) ) ) return false;
			buffer.type = 'xetv';
			return true;
		}

		// binding de uma textura JA carregada (status 3 e data != 0); 0 = ainda nao
		[[nodiscard]] std::uintptr_t loaded_binding( const std::string& path, bool& fault )
		{
			resource_buffer buffer{};
			if ( !addresses::globals::resource_system || !fill_buffer( buffer, path ) ) { fault = true; return 0; }
			int status{};
			std::uintptr_t binding{};
			if ( !query( &buffer, status, binding ) ) { fault = true; return 0; }
			if ( status != k_rs_loaded || !binding || !memory::safe_read<std::uintptr_t>( binding ).value_or( 0 ) ) return 0;
			return binding;
		}

		// Precache sincrono (thread do jogo): arquivo solto escrito em runtime so
		// existe pro resource system depois disso.
		[[nodiscard]] bool precache( const std::string& path )
		{
			const auto precache_fn = PATTERN( patterns::resource_system_precache );
			resource_buffer buffer{};
			if ( !precache_fn || !addresses::globals::resource_system || !fill_buffer( buffer, path ) ) return false;
			return invoke( precache_fn, addresses::globals::resource_system, &buffer, "" );
		}

		void clean_output_dir( )
		{
			if ( g_cleaned.exchange( true ) ) return;
			const auto game = game_path::csgo_directory( );
			if ( !game ) return;
			std::error_code error;
			const auto dir = *game / k_output_dir;
			if ( !std::filesystem::is_directory( dir, error ) ) return;
			for ( const auto& entry : std::filesystem::directory_iterator( dir, error ) )
				if ( entry.path( ).extension( ) == ".vtex_c" ) std::filesystem::remove( entry.path( ), error );
		}

		[[nodiscard]] std::uint64_t code_hash( const std::string& code )
		{
			std::uint64_t h = 0xcbf29ce484222325ull;
			for ( const auto c : code ) h = ( h ^ static_cast< std::uint8_t >( c ) ) * 0x100000001b3ull;
			return h;
		}

		void start_worker( const std::string& code )
		{
			{
				std::lock_guard lock{ g_mutex };
				if ( g_worker_busy || g_failed || std::chrono::steady_clock::now( ) < g_retry_at ) return;
				g_worker_busy = true;
				g_job_code = code;
				g_status = "Generating...";
			}
			threadpool::run( [ code ]( )
				{
					clean_output_dir( );
					const auto started = std::chrono::steady_clock::now( );
					auto stock = g_econ_item_system.find_game_file( k_stock_prefix );
					std::string texture, error;
					bool layout_failed{};
					if ( stock.empty( ) ) error = "C4 screen texture not found in pak01.";
					else
					{
						const auto raw = g_econ_item_system.read_game_file( stock );
						std::vector<std::uint8_t> file( raw.size( ) );
						if ( !raw.empty( ) ) std::memcpy( file.data( ), raw.data( ), raw.size( ) );
						const auto out = file.empty( ) ? std::vector<std::uint8_t>{} : build_vtex( file, code );
						const auto game = game_path::csgo_directory( );
						if ( out.empty( ) ) { error = "C4 screen texture changed; update needed."; layout_failed = !file.empty( ); }
						else if ( !game ) error = "Game folder not found.";
						else
						{
							char name[ 64 ]{};
							std::snprintf( name, sizeof( name ), "c4_digits_%016llx", static_cast< unsigned long long >( code_hash( code ) ) );
							std::error_code ec;
							const auto dir = *game / k_output_dir;
							std::filesystem::create_directories( dir, ec );
							const auto path = dir / ( std::string( name ) + ".vtex_c" );
							std::ofstream stream( path, std::ios::binary | std::ios::trunc );
							stream.write( reinterpret_cast< const char* >( out.data( ) ), static_cast< std::streamsize >( out.size( ) ) );
							stream.close( );
							if ( stream.fail( ) ) error = "Could not write the texture.";
							else texture = std::string( k_output_dir ) + "/" + name + ".vtex";
						}
					}
					const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now( ) - started ).count( );
					logging::console::print( xs( "[bomb code] generate code={} stock={} texture={} ms={} {}" ), code, stock, texture, ms, error );

					std::lock_guard lock{ g_mutex };
					g_worker_busy = false;
					g_failed = layout_failed;
					if ( !stock.empty( ) ) g_stock_texture = stock + ".vtex";
					if ( texture.empty( ) ) { g_status = error; g_retry_at = std::chrono::steady_clock::now( ) + std::chrono::seconds( 5 ); return; }
					g_ready_code = code;
					g_ready_texture = texture;
					g_status = "Waiting for the C4...";
				}, threadpool::job_priority::low );
		}

		void restore_swap( )
		{
			if ( g_stock_binding && g_stock_data && g_copy_data
				&& memory::safe_read<std::uintptr_t>( g_stock_binding ).value_or( 0 ) == g_copy_data )
			{
				( void ) memory::safe_write( g_stock_binding, g_stock_data );
			}
			g_stock_binding = 0;
			g_stock_data = 0;
			g_applied_code.clear( );
		}

		void drop_copy( )
		{
			// so depois do restore: nenhum binding stock aponta mais pro data da copia
			if ( g_copy_binding ) release_ref( g_copy_binding );
			g_copy_binding = 0;
			g_copy_data = 0;
			g_copy_code.clear( );
		}
	}

	void on_game_frame( )
	{
		const auto& cfg = settings::g_changer.bomb_code;
		const auto wanted = cfg.enabled.value ? sanitize( cfg.code.value ) : std::string{};

		if ( wanted.empty( ) || g_faulted )
		{
			if ( g_stock_binding || g_copy_binding )
			{
				restore_swap( );
				drop_copy( );
				logging::console::print( xs( "[bomb code] restored stock texture" ) );
			}
			if ( wanted.empty( ) ) set_status( {} );
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		if ( now < g_next_poll ) return;
		g_next_poll = now + k_poll;

		std::string ready_code, ready_texture, stock_texture;
		bool busy{}, failed{};
		{
			std::lock_guard lock{ g_mutex };
			ready_code = g_ready_code;
			ready_texture = g_ready_texture;
			stock_texture = g_stock_texture;
			busy = g_worker_busy;
			failed = g_failed;
		}
		if ( failed ) return;
		if ( ready_code != wanted )
		{
			// debounce natural: o worker gera um por vez e pega o codigo atual
			if ( !busy ) start_worker( wanted );
			return;
		}

		// copia carregada e com ref nossa
		if ( g_copy_code != wanted )
		{
			bool fault{};
			auto binding = loaded_binding( ready_texture, fault );
			if ( !binding && !fault )
			{
				if ( !precache( ready_texture ) ) fault = true;
				else binding = loaded_binding( ready_texture, fault );
			}
			if ( fault )
			{
				g_faulted = true;
				set_status( "Resource system unavailable." );
				logging::console::print( xs( "[bomb code] resource system fault; feature off until reinject" ) );
				return;
			}
			if ( !binding ) return; // carregando
			if ( !add_ref( binding ) ) { g_faulted = true; return; }
			// codigo novo: devolve o stock antes de largar a copia velha
			restore_swap( );
			drop_copy( );
			g_copy_binding = binding;
			g_copy_data = memory::safe_read<std::uintptr_t>( binding ).value_or( 0 );
			g_copy_code = wanted;
		}

		// stock: so existe depois que o modelo da C4 carregou no mapa
		if ( stock_texture.empty( ) ) return;
		bool fault{};
		const auto stock = loaded_binding( stock_texture, fault );
		if ( fault ) { g_faulted = true; return; }
		if ( !stock || stock == g_copy_binding )
		{
			if ( g_stock_binding ) restore_swap( );
			set_status( "Waiting for the C4..." );
			return;
		}

		const auto live = memory::safe_read<std::uintptr_t>( stock ).value_or( 0 );
		const auto copy_data = memory::safe_read<std::uintptr_t>( g_copy_binding ).value_or( 0 );
		if ( !copy_data )
		{
			// copia purgada/descarregada: refaz do zero no proximo poll
			restore_swap( );
			drop_copy( );
			return;
		}
		g_copy_data = copy_data;
		if ( g_stock_binding == stock && live == copy_data && g_applied_code == wanted ) return;

		// stock recarregado (ou primeira troca): o data atual e o original
		if ( live != copy_data ) g_stock_data = live;
		else if ( !g_stock_data )
		{
			// ja aponta pra copia sem o original guardado: nao ha como restaurar.
			// A ref da copia fica pra sempre (vaza de proposito): soltar deixaria o
			// stock apontando pra memoria que o GC do resource system libera.
			g_copy_binding = 0;
			g_copy_data = 0;
			g_copy_code.clear( );
			g_faulted = true;
			logging::console::print( xs( "[bomb code] stock already points to the copy; feature off" ) );
			return;
		}
		g_stock_binding = stock;
		if ( !memory::safe_write( stock, copy_data ) )
		{
			g_faulted = true;
			logging::console::print( xs( "[bomb code] stock binding write failed" ) );
			return;
		}
		g_applied_code = wanted;
		set_status( "Applied" );
		logging::console::print( xs( "[bomb code] applied code={} stock={} binding={:#x} data {:#x}->{:#x}" ),
			wanted, stock_texture, stock, g_stock_data, copy_data );
	}

	void release( )
	{
		restore_swap( );
		drop_copy( );
		g_next_poll = {};
	}

	void shutdown( )
	{
		release( );
	}

	std::string status( )
	{
		std::lock_guard lock{ g_mutex };
		return g_status;
	}

} // namespace features::changer::bomb_code
