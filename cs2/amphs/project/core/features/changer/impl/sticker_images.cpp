#include <pch/pch.hpp>
#include <core/features/changer/sticker_images.hpp>
#include <core/features/changer/sticker_image_vtex.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/game_path.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/threadpool/threadpool.hpp>

// Parte que roda no jogo: escolhe um adesivo portador pra cada imagem em uso,
// gera o vtex_c (worker) e troca o binding da textura do portador pela copia
// (mesma tecnica do bomb_code.cpp: binding+0 = data do recurso). As duas pontas
// ficam vivas com _InterlockedIncrement(binding+0x20): a copia, pra nao ser
// purgada enquanto o stock aponta pra ela; o stock, porque fomos NOS que o
// carregamos antes do jogo precisar. Restaurado no level shutdown e no unload.

namespace features::changer::sticker_images {
	namespace {
		constexpr const char* k_output_dir{ "materials/amphs_stk" };
		constexpr std::size_t k_rs_status_index{ 0x198 / 8 }; // 3 = carregado
		constexpr std::size_t k_rs_binding_index{ 0x278 / 8 }; // FindOrRegister
		constexpr int k_rs_loaded{ 3 };
		constexpr std::uintptr_t k_binding_refcount{ 0x20 };
		constexpr auto k_poll = std::chrono::milliseconds( 200 );
		constexpr std::uint64_t k_request_ttl_ms{ 20000 };
		constexpr std::size_t k_max_file{ 32u << 20 };
		constexpr std::size_t k_pool{ 26 };
		constexpr std::size_t k_request_slots{ 48 };
		// capsules de 2014 em ordem de preferencia (os mais raros primeiro)
		constexpr std::string_view k_carrier_dirs[]{ "dreamhack/", "standard/", "stickers2/" };
		constexpr std::string_view k_variant_words[]{ "holo", "foil", "gold", "glitter", "lenticular" };

		struct resource_buffer
		{
			std::uint32_t length{};
			std::uint32_t flags{ 0xc00000c8 };
			union { std::uintptr_t ptr; std::uint8_t data[ 0xc8 ]; };
			std::uintptr_t unknown{};
			std::uintptr_t type{};
		};

		// ── pedidos e resultado: lidos por qualquer thread (resolve_kit) ─────
		struct request_slot
		{
			std::atomic<int> image{ 0 };
			std::atomic<std::uint64_t> tick{ 0 };
		};
		struct resolved_slot
		{
			std::atomic<int> image{ 0 };
			std::atomic<int> carrier{ 0 };
		};
		std::array<request_slot, k_request_slots> g_requests{};
		std::array<resolved_slot, k_pool> g_resolved{};
		std::atomic<std::uint32_t> g_generation{ 1 };

		// ── worker (mutex) ───────────────────────────────────────────────────
		struct job_result
		{
			std::size_t slot{};
			int image{};
			std::uint64_t stamp{};
			std::string texture{}; // "materials/amphs_stk/<..>.vtex", vazio = falhou
			std::string stock{};   // "stickers/<..>.vtex" do portador
			std::string error{};
			bool carrier_bad{};
		};
		std::mutex g_mutex{};
		bool g_job_busy{};
		std::vector<job_result> g_done{};
		std::unordered_map<int, std::string> g_status{};
		std::atomic_bool g_cleaned{ false };

		// ── portadores e troca (so thread do jogo) ───────────────────────────
		struct carrier
		{
			int kit{};
			std::string material{};
			bool bad{};
			// atribuicao
			int image{};
			std::uint64_t stamp{};
			std::uint64_t last_request{};
			// textura gerada pra (ready_image, ready_stamp)
			int ready_image{};
			std::uint64_t ready_stamp{};
			std::string ready_texture{};
			std::string stock_texture{};
			bool failed{}; // imagem que nao decodifica: nao tenta de novo ate o arquivo mudar
			// troca
			std::string copy_texture{};
			std::uintptr_t copy_binding{}, copy_data{};
			std::uintptr_t stock_binding{}, stock_data{};
			bool stock_ref{};
			std::chrono::steady_clock::time_point next_precache{};
			std::chrono::steady_clock::time_point next_copy_precache{};
		};
		std::vector<carrier> g_carriers{};
		bool g_pool_built{};
		bool g_faulted{};
		std::chrono::steady_clock::time_point g_next_poll{};

		void set_status( int image, std::string text )
		{
			std::lock_guard lock{ g_mutex };
			g_status[ image ] = std::move( text );
		}

		void bump_generation( )
		{
			g_generation.fetch_add( 1, std::memory_order_relaxed );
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

		// Precache sincrono (thread do jogo).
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

		[[nodiscard]] std::vector<std::uint8_t> as_bytes( const std::vector<std::byte>& raw )
		{
			std::vector<std::uint8_t> out( raw.size( ) );
			if ( !raw.empty( ) ) std::memcpy( out.data( ), raw.data( ), raw.size( ) );
			return out;
		}

		// Monta o pool na 1a vez: kits de papel dos capsules de 2014, por pasta e id.
		void build_pool( )
		{
			if ( g_pool_built ) return;
			const auto& kits = g_econ_item_system.sticker_kits( );
			if ( kits.empty( ) ) return; // items_game ainda nao parseado
			g_pool_built = true;
			for ( const auto dir : k_carrier_dirs )
			{
				std::vector<carrier> group{};
				for ( const auto& kit : kits )
				{
					if ( !kit.material.starts_with( dir ) ) continue;
					const auto variant = std::any_of( std::begin( k_variant_words ), std::end( k_variant_words ),
						[ & ]( std::string_view word ) { return kit.material.find( word ) != std::string::npos; } );
					if ( variant ) continue;
					carrier c{};
					c.kit = kit.id;
					c.material = kit.material;
					group.push_back( std::move( c ) );
				}
				std::sort( group.begin( ), group.end( ), [ ]( const carrier& a, const carrier& b ) { return a.kit < b.kit; } );
				for ( auto& c : group )
					if ( g_carriers.size( ) < k_pool ) g_carriers.push_back( std::move( c ) );
			}
			logging::console::print( xs( "[sticker image] carrier pool={}" ), g_carriers.size( ) );
		}

		void start_job( std::size_t slot, const carrier& c, std::wstring path )
		{
			{
				std::lock_guard lock{ g_mutex };
				if ( g_job_busy ) return;
				g_job_busy = true;
				g_status[ c.image ] = "Preparing...";
			}
			threadpool::run( [ slot, kit = c.kit, material = c.material, image = c.image, stamp = c.stamp, path = std::move( path ) ]( )
				{
					clean_output_dir( );
					const auto started = std::chrono::steady_clock::now( );
					job_result result{ slot, image, stamp };

					// portador: .vmat com exatamente 1 textura propria, BC7 1024
					std::vector<std::uint8_t> original{};
					{
						const auto vmat = as_bytes( g_econ_item_system.read_game_file( "stickers/" + material + ".vmat" ) );
						const auto textures = vtex::external_textures( vmat, "stickers/" );
						if ( textures.size( ) == 1 )
						{
							result.stock = textures.front( );
							original = as_bytes( g_econ_item_system.read_game_file( result.stock.substr( 0, result.stock.size( ) - 5 ) ) );
						}
						if ( original.empty( ) ) { result.carrier_bad = true; result.error = "Carrier sticker changed; update needed."; }
					}

					std::vector<std::uint8_t> out{};
					if ( !result.carrier_bad )
					{
						std::vector<std::uint8_t> file{};
						{
							std::ifstream stream( std::filesystem::path{ path }, std::ios::binary | std::ios::ate );
							const auto size = stream ? static_cast< std::size_t >( stream.tellg( ) ) : 0;
							if ( size && size <= k_max_file )
							{
								file.resize( size );
								stream.seekg( 0 );
								stream.read( reinterpret_cast< char* >( file.data( ) ), static_cast< std::streamsize >( size ) );
								if ( !stream ) file.clear( );
							}
						}
						if ( file.empty( ) ) result.error = "Could not read the image file.";
						else
						{
							// WIC precisa de COM nesta thread (worker do threadpool nao tem)
							const auto com = CoInitializeEx( nullptr, COINIT_MULTITHREADED );
							auto image_rgba = vtex::decode_fit( file, result.error );
							if ( SUCCEEDED( com ) ) CoUninitialize( );
							if ( !image_rgba.rgba.empty( ) )
							{
								vtex::bleed( image_rgba );
								out = vtex::build( original, image_rgba );
								if ( out.empty( ) ) { result.carrier_bad = true; result.error = "Carrier sticker changed; update needed."; }
							}
						}
					}

					if ( !out.empty( ) )
					{
						const auto game = game_path::csgo_directory( );
						if ( !game ) result.error = "Game folder not found.";
						else
						{
							char name[ 96 ]{};
							std::snprintf( name, sizeof( name ), "s%d_%d_%016llx", kit, image, static_cast< unsigned long long >( stamp ) );
							std::error_code ec;
							const auto dir = *game / k_output_dir;
							std::filesystem::create_directories( dir, ec );
							std::ofstream stream( dir / ( std::string( name ) + ".vtex_c" ), std::ios::binary | std::ios::trunc );
							stream.write( reinterpret_cast< const char* >( out.data( ) ), static_cast< std::streamsize >( out.size( ) ) );
							stream.close( );
							if ( stream.fail( ) ) result.error = "Could not write the texture.";
							else result.texture = std::string( k_output_dir ) + "/" + name + ".vtex";
						}
					}

					const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now( ) - started ).count( );
					logging::console::print( xs( "[sticker image] generate image={} carrier={} stock={} texture={} ms={} {}" ),
						image, kit, result.stock, result.texture, ms, result.error );

					std::lock_guard lock{ g_mutex };
					g_job_busy = false;
					if ( !result.error.empty( ) ) g_status[ image ] = result.error;
					g_done.push_back( std::move( result ) );
				}, threadpool::job_priority::low );
		}

		void publish( std::size_t slot, int image, int kit )
		{
			auto& out = g_resolved[ slot ];
			if ( out.image.load( std::memory_order_relaxed ) == image && out.carrier.load( std::memory_order_relaxed ) == kit ) return;
			out.image.store( 0, std::memory_order_release );
			out.carrier.store( kit, std::memory_order_release );
			out.image.store( image, std::memory_order_release );
			bump_generation( );
		}

		void unpublish( std::size_t slot )
		{
			if ( g_resolved[ slot ].image.exchange( 0, std::memory_order_acq_rel ) ) bump_generation( );
		}

		// stock volta pro data original; a ref do stock sai junto
		void restore_swap( carrier& c )
		{
			if ( c.stock_binding && c.stock_data && c.copy_data
				&& memory::safe_read<std::uintptr_t>( c.stock_binding ).value_or( 0 ) == c.copy_data )
			{
				( void ) memory::safe_write( c.stock_binding, c.stock_data );
			}
			if ( c.stock_binding && c.stock_ref ) release_ref( c.stock_binding );
			c.stock_binding = 0;
			c.stock_data = 0;
			c.stock_ref = false;
		}

		// so depois do restore: nenhum stock aponta mais pro data da copia
		void drop_copy( carrier& c )
		{
			if ( c.copy_binding ) release_ref( c.copy_binding );
			c.copy_binding = 0;
			c.copy_data = 0;
			c.copy_texture.clear( );
		}

		void unassign( std::size_t slot )
		{
			auto& c = g_carriers[ slot ];
			unpublish( slot );
			restore_swap( c );
			drop_copy( c );
			c.image = 0;
			c.stamp = 0;
			c.failed = false;
		}

		void fault( const char* what )
		{
			g_faulted = true;
			for ( std::size_t i = 0; i < g_carriers.size( ); ++i ) unpublish( i );
			logging::console::print( xs( "[sticker image] {}; feature off until reinject" ), what );
		}

		// Uma passada do portador: copia carregada -> stock carregado -> troca.
		void drive( std::size_t slot )
		{
			auto& c = g_carriers[ slot ];
			if ( !c.image || c.bad || c.failed ) return;
			if ( c.ready_image != c.image || c.ready_stamp != c.stamp || c.ready_texture.empty( ) || c.stock_texture.empty( ) ) return;

			// copia com ref nossa
			if ( c.copy_texture != c.ready_texture || !c.copy_binding )
			{
				bool bad{};
				auto binding = loaded_binding( c.ready_texture, bad );
				if ( !binding && !bad )
				{
					// precache e sincrono: 1 tentativa a cada 2 s por portador, senao uma
					// textura que nao carrega viraria um engasgo por poll
					const auto now = std::chrono::steady_clock::now( );
					if ( now < c.next_copy_precache ) return;
					c.next_copy_precache = now + std::chrono::seconds( 2 );
					if ( !precache( c.ready_texture ) ) bad = true;
					else binding = loaded_binding( c.ready_texture, bad );
				}
				if ( bad ) { fault( "resource system fault (copy)" ); return; }
				if ( !binding ) return; // carregando
				if ( !add_ref( binding ) ) { fault( "copy ref failed" ); return; }
				// imagem nova no mesmo portador: devolve o stock antes de largar a copia velha
				unpublish( slot );
				restore_swap( c );
				drop_copy( c );
				c.copy_binding = binding;
				c.copy_data = memory::safe_read<std::uintptr_t>( binding ).value_or( 0 );
				c.copy_texture = c.ready_texture;
			}

			const auto copy_data = memory::safe_read<std::uintptr_t>( c.copy_binding ).value_or( 0 );
			if ( !copy_data )
			{
				// copia purgada/descarregada: refaz do zero no proximo poll
				unpublish( slot );
				restore_swap( c );
				drop_copy( c );
				return;
			}
			c.copy_data = copy_data;

			// stock: carregamos nos mesmos, pra troca existir antes do jogo montar a arma
			bool bad{};
			auto stock = loaded_binding( c.stock_texture, bad );
			if ( bad ) { fault( "resource system fault (stock)" ); return; }
			if ( !stock )
			{
				const auto now = std::chrono::steady_clock::now( );
				if ( now >= c.next_precache )
				{
					c.next_precache = now + std::chrono::seconds( 2 );
					if ( !precache( c.stock_texture ) ) { fault( "stock precache failed" ); return; }
					stock = loaded_binding( c.stock_texture, bad );
					if ( bad ) { fault( "resource system fault (stock)" ); return; }
				}
				if ( !stock )
				{
					if ( c.stock_binding ) { unpublish( slot ); restore_swap( c ); }
					return;
				}
			}
			if ( stock == c.copy_binding ) return;

			if ( c.stock_binding && c.stock_binding != stock )
			{
				// stock recarregado em outro binding: solta o velho
				unpublish( slot );
				restore_swap( c );
			}
			const auto live = memory::safe_read<std::uintptr_t>( stock ).value_or( 0 );
			if ( c.stock_binding == stock && live == copy_data )
			{
				publish( slot, c.image, c.kit );
				return;
			}
			if ( live != copy_data ) c.stock_data = live;
			else if ( !c.stock_data )
			{
				// ja aponta pra copia sem o original guardado: nao ha como restaurar.
				// A ref da copia fica pra sempre (vaza de proposito).
				c.copy_binding = 0;
				c.copy_data = 0;
				c.copy_texture.clear( );
				c.bad = true;
				unpublish( slot );
				logging::console::print( xs( "[sticker image] stock already points to a copy; carrier {} dropped" ), c.kit );
				return;
			}
			if ( !c.stock_ref )
			{
				if ( !add_ref( stock ) ) { fault( "stock ref failed" ); return; }
				c.stock_ref = true;
			}
			c.stock_binding = stock;
			if ( !memory::safe_write( stock, copy_data ) ) { fault( "stock binding write failed" ); return; }
			publish( slot, c.image, c.kit );
			set_status( c.image, "Applied" );
			logging::console::print( xs( "[sticker image] applied image={} carrier={} stock={} binding={:#x} data {:#x}->{:#x}" ),
				c.image, c.kit, c.stock_texture, stock, c.stock_data, copy_data );
		}
	} // namespace

	int resolve_kit( int kit )
	{
		if ( !is_custom( kit ) ) return kit;

		const auto now = GetTickCount64( );
		auto known{ false };
		for ( auto& request : g_requests )
		{
			if ( request.image.load( std::memory_order_relaxed ) != kit ) continue;
			request.tick.store( now, std::memory_order_relaxed );
			known = true;
			break;
		}
		if ( !known )
		{
			for ( auto& request : g_requests )
			{
				auto expected{ 0 };
				if ( !request.image.compare_exchange_strong( expected, kit ) ) continue;
				request.tick.store( now, std::memory_order_relaxed );
				break;
			}
		}

		for ( const auto& slot : g_resolved )
			if ( slot.image.load( std::memory_order_acquire ) == kit ) return slot.carrier.load( std::memory_order_acquire );
		return 0;
	}

	std::uint32_t generation( )
	{
		return g_generation.load( std::memory_order_relaxed );
	}

	std::string status( int id )
	{
		std::lock_guard lock{ g_mutex };
		const auto it = g_status.find( id );
		return it == g_status.end( ) ? std::string{} : it->second;
	}

	void on_game_frame( )
	{
		if ( g_faulted ) return;
		const auto now = std::chrono::steady_clock::now( );
		if ( now < g_next_poll ) return;
		g_next_poll = now + k_poll;

		// pedidos vivos (resolve_kit chamado nos ultimos segundos)
		const auto tick = GetTickCount64( );
		std::vector<std::pair<int, std::uint64_t>> wanted{};
		for ( auto& request : g_requests )
		{
			const auto image = request.image.load( std::memory_order_relaxed );
			if ( !image ) continue;
			const auto seen = request.tick.load( std::memory_order_relaxed );
			if ( tick > seen && tick - seen > k_request_ttl_ms ) { request.image.store( 0, std::memory_order_relaxed ); continue; }
			if ( std::none_of( wanted.begin( ), wanted.end( ), [ image ]( const auto& w ) { return w.first == image; } ) )
				wanted.emplace_back( image, seen );
		}
		if ( wanted.empty( ) && std::none_of( g_carriers.begin( ), g_carriers.end( ), [ ]( const carrier& c ) { return c.image != 0; } ) ) return;

		build_pool( );
		if ( g_carriers.empty( ) ) return;
		// pasta relida a cada 3 s daqui (arquivo trocado = carimbo novo); o menu
		// aberto na aba My images relê por conta propria
		{
			static std::chrono::steady_clock::time_point next_refresh{};
			if ( now >= next_refresh )
			{
				next_refresh = now + std::chrono::seconds( 3 );
				refresh( );
			}
		}

		// resultados do worker
		{
			std::vector<job_result> done{};
			{
				std::lock_guard lock{ g_mutex };
				done.swap( g_done );
			}
			for ( auto& result : done )
			{
				if ( result.slot >= g_carriers.size( ) ) continue;
				auto& c = g_carriers[ result.slot ];
				if ( result.carrier_bad )
				{
					// portador inutil: a imagem volta pra fila e pega outro
					c.bad = true;
					if ( c.image == result.image ) unassign( result.slot );
					continue;
				}
				if ( c.image != result.image || c.stamp != result.stamp ) continue; // trocou no meio
				if ( result.texture.empty( ) ) { c.failed = true; continue; }
				c.ready_image = result.image;
				c.ready_stamp = result.stamp;
				c.ready_texture = std::move( result.texture );
				c.stock_texture = std::move( result.stock );
			}
		}

		// atribuicao
		for ( const auto& [image, seen] : wanted )
		{
			std::wstring path{};
			std::uint64_t stamp{};
			if ( !locate( image, path, stamp ) )
			{
				// config carregado antes de alguem abrir o menu: a biblioteca ainda
				// nao foi lida (refresh tem o proprio limite de 1x por segundo)
				refresh( );
				if ( !locate( image, path, stamp ) )
				{
					set_status( image, "Image file not found." );
					continue;
				}
			}
			auto it = std::find_if( g_carriers.begin( ), g_carriers.end( ), [ image ]( const carrier& c ) { return c.image == image; } );
			if ( it == g_carriers.end( ) )
			{
				// livre primeiro; senao o que ha mais tempo nao e pedido (e nao esta na lista de agora)
				it = std::find_if( g_carriers.begin( ), g_carriers.end( ), [ ]( const carrier& c ) { return !c.image && !c.bad; } );
				if ( it == g_carriers.end( ) )
				{
					auto oldest = g_carriers.end( );
					for ( auto c = g_carriers.begin( ); c != g_carriers.end( ); ++c )
					{
						if ( c->bad || std::any_of( wanted.begin( ), wanted.end( ), [ & ]( const auto& w ) { return w.first == c->image; } ) ) continue;
						if ( oldest == g_carriers.end( ) || c->last_request < oldest->last_request ) oldest = c;
					}
					if ( oldest == g_carriers.end( ) ) { set_status( image, "Too many images in use." ); continue; }
					unassign( static_cast< std::size_t >( oldest - g_carriers.begin( ) ) );
					it = oldest;
				}
				it->image = image;
				it->stamp = stamp;
				it->failed = false;
				logging::console::print( xs( "[sticker image] image={} -> carrier={} ({})" ), image, it->kit, it->material );
			}
			else if ( it->stamp != stamp )
			{
				// arquivo trocado: mesma vaga, textura nova
				it->stamp = stamp;
				it->failed = false;
			}
			it->last_request = seen;

			if ( !it->failed && ( it->ready_image != it->image || it->ready_stamp != it->stamp ) )
				start_job( static_cast< std::size_t >( it - g_carriers.begin( ) ), *it, std::move( path ) );
		}

		for ( std::size_t slot = 0; slot < g_carriers.size( ) && !g_faulted; ++slot ) drive( slot );
	}

	void release( )
	{
		for ( std::size_t slot = 0; slot < g_carriers.size( ); ++slot )
		{
			auto& c = g_carriers[ slot ];
			unpublish( slot );
			restore_swap( c );
			drop_copy( c );
		}
		g_next_poll = {};
	}

	void shutdown( )
	{
		release( );
	}

} // namespace features::changer::sticker_images
