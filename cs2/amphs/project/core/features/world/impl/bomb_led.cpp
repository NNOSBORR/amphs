#include <pch/pch.hpp>
#include <core/features/changer/changer.hpp>
#include <core/features/features.hpp>
#include <core/features/world/bomb_led.hpp>
#include <core/features/world/bomb_led_texture.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/game_path.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/threadpool/threadpool.hpp>

// Troca da textura de cor da C4 (mesma tecnica do bomb code, changer/impl/bomb_code.cpp):
// binding+0 = data do recurso. O binding STOCK do c4_color passa a apontar pro data da
// copia (vtex_c gerado em csgo/materials/amphs_c4led/), viva com _InterlockedIncrement
// (binding+0x20). Restaurado no off, troca de cor, level shutdown e unload.
// Pasta propria: o bomb code limpa materials/amphs_c4 inteira no 1o worker.

namespace features::world::bomb_led {
	namespace {
		constexpr const char* k_color_prefix{ "weapons/models/c4/materials/c4_color_psd_" };
		constexpr const char* k_mask_prefix{ "weapons/models/c4/materials/c4_led_selfillum_psd_" };
		constexpr const char* k_output_dir{ "materials/amphs_c4led" };
		constexpr std::size_t k_rs_status_index{ 0x198 / 8 }; // 3 = carregado
		constexpr std::size_t k_rs_binding_index{ 0x278 / 8 }; // FindOrRegister
		constexpr int k_rs_loaded{ 3 };
		constexpr std::uintptr_t k_binding_refcount{ 0x20 };
		constexpr auto k_poll = std::chrono::milliseconds( 250 );
		constexpr auto k_settle = std::chrono::milliseconds( 300 ); // color picker arrastando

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
		std::uint32_t g_ready_key{};     // 0 = nada pronto
		std::string g_ready_texture{};   // "materials/amphs_c4led/<..>.vtex"
		std::string g_stock_texture{};   // "weapons/models/c4/materials/c4_color_psd_<hash>.vtex"
		bool g_worker_busy{};
		bool g_failed{};                 // layout inesperado: nao tenta de novo
		std::chrono::steady_clock::time_point g_retry_at{};
		std::atomic_bool g_cleaned{ false };

		// ── estado da troca (so thread do jogo) ─────────────────────────────
		std::uint32_t g_applied_key{};
		std::uintptr_t g_stock_binding{};
		std::uintptr_t g_stock_data{};   // data original do stock
		std::uintptr_t g_copy_binding{}; // copia com ref nossa
		std::uintptr_t g_copy_data{};
		std::uint32_t g_copy_key{};
		std::string g_copy_file{};       // nome do arquivo da copia em uso (o worker nao apaga)
		bool g_faulted{};
		std::uint32_t g_pending_key{};
		std::chrono::steady_clock::time_point g_pending_since{};
		std::chrono::steady_clock::time_point g_next_poll{};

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

		// arquivos velhos (cores anteriores, sessoes anteriores) menos o em uso
		void clean_output_dir( const std::string& keep )
		{
			const auto game = game_path::csgo_directory( );
			if ( !game ) return;
			std::error_code error;
			const auto dir = *game / k_output_dir;
			if ( !std::filesystem::is_directory( dir, error ) ) return;
			for ( const auto& entry : std::filesystem::directory_iterator( dir, error ) )
				if ( entry.path( ).extension( ) == ".vtex_c" && entry.path( ).stem( ).string( ) != keep )
					std::filesystem::remove( entry.path( ), error );
		}

		[[nodiscard]] std::vector<std::uint8_t> read_stock( const std::string& path )
		{
			const auto raw = features::changer::g_econ_item_system.read_game_file( path );
			std::vector<std::uint8_t> out( raw.size( ) );
			if ( !raw.empty( ) ) std::memcpy( out.data( ), raw.data( ), raw.size( ) );
			return out;
		}

		// rgb + brilho em decimos; nunca 0 (0 = nada pronto)
		[[nodiscard]] std::uint32_t make_key( const xdraw::color& color, float brightness )
		{
			const auto b = static_cast< std::uint32_t >( std::lround( std::clamp( std::isfinite( brightness ) ? brightness : 1.0f, 0.2f, 8.0f ) * 10.0f ) );
			return ( static_cast< std::uint32_t >( color.r ) | ( static_cast< std::uint32_t >( color.g ) << 8 ) | ( static_cast< std::uint32_t >( color.b ) << 16 ) | ( b << 24 ) ) | 0x80000000u;
		}

		void start_worker( std::uint32_t key, std::string keep )
		{
			{
				std::lock_guard lock{ g_mutex };
				if ( g_worker_busy || g_failed || std::chrono::steady_clock::now( ) < g_retry_at ) return;
				g_worker_busy = true;
			}
			threadpool::run( [ key, keep ]( )
				{
					const auto started = std::chrono::steady_clock::now( );
					if ( !g_cleaned.exchange( true ) ) clean_output_dir( keep );
					auto& econ = features::changer::g_econ_item_system;
					const auto color_stock = econ.find_game_file( k_color_prefix );
					const auto mask_stock = econ.find_game_file( k_mask_prefix );
					std::string texture, name_out, error;
					bool layout_failed{};
					if ( color_stock.empty( ) || mask_stock.empty( ) ) error = "C4 textures not found in pak01";
					else
					{
						const auto color_file = read_stock( color_stock );
						const auto mask_file = read_stock( mask_stock );
						const auto r = static_cast< std::uint8_t >( key & 0xFF ), g = static_cast< std::uint8_t >( ( key >> 8 ) & 0xFF ),
							b = static_cast< std::uint8_t >( ( key >> 16 ) & 0xFF );
						const auto brightness = static_cast< float >( ( key >> 24 ) & 0x7F ) / 10.0f;
						const auto out = color_file.empty( ) || mask_file.empty( ) ? std::vector<std::uint8_t>{} : build_vtex( color_file, mask_file, r, g, b, brightness );
						const auto game = game_path::csgo_directory( );
						if ( out.empty( ) ) { error = "unexpected texture layout"; layout_failed = !color_file.empty( ) && !mask_file.empty( ); }
						else if ( !game ) error = "game folder not found";
						else
						{
							char name[ 48 ]{};
							std::snprintf( name, sizeof( name ), "c4_color_%08x", key );
							std::error_code ec;
							const auto dir = *game / k_output_dir;
							std::filesystem::create_directories( dir, ec );
							// as cores intermediarias do arraste nunca carregaram: so a em uso fica
							clean_output_dir( keep );
							const auto path = dir / ( std::string( name ) + ".vtex_c" );
							std::ofstream stream( path, std::ios::binary | std::ios::trunc );
							stream.write( reinterpret_cast< const char* >( out.data( ) ), static_cast< std::streamsize >( out.size( ) ) );
							stream.close( );
							if ( stream.fail( ) ) error = "could not write the texture";
							else texture = std::string( k_output_dir ) + "/" + name + ".vtex";
						}
					}
					const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now( ) - started ).count( );
					logging::console::print( xs( "[bomb led] generate key={:#x} stock={} texture={} ms={} {}" ), key, color_stock, texture, ms, error );

					std::lock_guard lock{ g_mutex };
					g_worker_busy = false;
					g_failed = layout_failed;
					if ( !color_stock.empty( ) ) g_stock_texture = color_stock + ".vtex";
					if ( texture.empty( ) ) { g_retry_at = std::chrono::steady_clock::now( ) + std::chrono::seconds( 5 ); return; }
					g_ready_key = key;
					g_ready_texture = texture;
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
			g_applied_key = 0;
		}

		void drop_copy( )
		{
			// so depois do restore: nenhum binding stock aponta mais pro data da copia
			if ( g_copy_binding ) release_ref( g_copy_binding );
			g_copy_binding = 0;
			g_copy_data = 0;
			g_copy_key = 0;
			g_copy_file.clear( );
		}
	}

	void on_game_frame( )
	{
		const auto& other = settings::g_esp.m_other;
		const auto wanted = other.bomb_light.value ? make_key( other.bomb_light_color.value, other.bomb_light_brightness.value ) : 0u;

		if ( !wanted || g_faulted )
		{
			if ( g_stock_binding || g_copy_binding )
			{
				restore_swap( );
				drop_copy( );
				logging::console::print( xs( "[bomb led] restored stock texture" ) );
			}
			g_pending_key = 0;
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		if ( wanted != g_pending_key )
		{
			g_pending_key = wanted;
			g_pending_since = now;
		}
		if ( now < g_next_poll ) return;
		g_next_poll = now + k_poll;

		std::uint32_t ready_key{};
		std::string ready_texture, stock_texture;
		bool busy{}, failed{};
		{
			std::lock_guard lock{ g_mutex };
			ready_key = g_ready_key;
			ready_texture = g_ready_texture;
			stock_texture = g_stock_texture;
			busy = g_worker_busy;
			failed = g_failed;
		}
		if ( failed ) return;
		if ( ready_key != wanted )
		{
			// 1a cor na hora; durante o arraste do picker espera assentar
			if ( !busy && ( !g_copy_key || now - g_pending_since >= k_settle ) ) start_worker( wanted, g_copy_file );
			if ( !g_copy_key ) return;
			// cor velha continua aplicada enquanto a nova gera
		}
		else if ( g_copy_key != wanted )
		{
			// copia nova carregada e com ref nossa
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
				logging::console::print( xs( "[bomb led] resource system fault; feature off until reinject" ) );
				return;
			}
			if ( !binding ) return; // carregando
			if ( !add_ref( binding ) ) { g_faulted = true; return; }
			// cor nova: devolve o stock antes de largar a copia velha
			restore_swap( );
			drop_copy( );
			g_copy_binding = binding;
			g_copy_data = memory::safe_read<std::uintptr_t>( binding ).value_or( 0 );
			g_copy_key = wanted;
			const auto slash = ready_texture.find_last_of( '/' );
			g_copy_file = ready_texture.substr( slash + 1, ready_texture.size( ) - slash - 1 - 5 ); // sem ".vtex"
		}
		if ( !g_copy_key ) return;

		// stock: so existe depois que o modelo da C4 carregou no mapa
		if ( stock_texture.empty( ) ) return;
		bool fault{};
		const auto stock = loaded_binding( stock_texture, fault );
		if ( fault ) { g_faulted = true; return; }
		if ( !stock || stock == g_copy_binding )
		{
			if ( g_stock_binding ) restore_swap( );
			return;
		}

		const auto live = memory::safe_read<std::uintptr_t>( stock ).value_or( 0 );
		const auto copy_data = memory::safe_read<std::uintptr_t>( g_copy_binding ).value_or( 0 );
		if ( !copy_data )
		{
			// copia purgada/descarregada: refaz do zero no proximo poll
			restore_swap( );
			drop_copy( );
			std::lock_guard lock{ g_mutex };
			g_ready_key = 0;
			return;
		}
		g_copy_data = copy_data;
		if ( g_stock_binding == stock && live == copy_data && g_applied_key == g_copy_key ) return;

		// stock recarregado (ou primeira troca): o data atual e o original
		if ( live != copy_data ) g_stock_data = live;
		else if ( !g_stock_data )
		{
			// ja aponta pra copia sem o original guardado: nao ha como restaurar.
			// A ref da copia fica pra sempre (vaza de proposito): soltar deixaria o
			// stock apontando pra memoria que o GC do resource system libera.
			g_copy_binding = 0;
			g_copy_data = 0;
			g_copy_key = 0;
			g_faulted = true;
			logging::console::print( xs( "[bomb led] stock already points to the copy; feature off" ) );
			return;
		}
		g_stock_binding = stock;
		if ( !memory::safe_write( stock, copy_data ) )
		{
			g_faulted = true;
			logging::console::print( xs( "[bomb led] stock binding write failed" ) );
			return;
		}
		g_applied_key = g_copy_key;
		logging::console::print( xs( "[bomb led] applied key={:#x} stock={} binding={:#x} data {:#x}->{:#x}" ),
			g_copy_key, stock_texture, stock, g_stock_data, copy_data );
	}

	void release( )
	{
		restore_swap( );
		drop_copy( );
		g_next_poll = {};
		// o arquivo da copia fica no disco: o mapa novo so precacheia de novo
	}

	void shutdown( )
	{
		restore_swap( );
		drop_copy( );
	}

} // namespace features::world::bomb_led
