#include <pch/pch.hpp>
#include <core/features/changer/sync_identity.hpp>
#include <core/features/changer/synchronization.hpp>
#include <core/features/changer/equipment.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/paintkit_colors.hpp>
#include <core/features/changer/paintkit_recolor.hpp>
#include <core/features/changer/paintkit_table.hpp>
#include <core/features/changer/skin_paint.hpp>
#include <core/features/changer/glove_tint.hpp>
#include <core/settings.hpp>
#include <core/features/preview/preview_item.hpp>
#include <protection/game_addresses.hpp>
#include <utilities/hooking/hooking.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/threadpool/threadpool.hpp>
#include <utilities/game_path.hpp>
#include <utilities/addresses/addresses.hpp>

namespace features::changer {

	namespace {

		// A CUtlString do nome e liberada PELO ENGINE com o allocator do tier0, entao
		// a string tem que sair do heap dele. Aqui sai de graca: utilities/overrides.cpp
		// ja redireciona o operator new global pro g_pMemAlloc do tier0.
		[[nodiscard]] char* tier0_dup( const char* text )
		{
			const auto length = std::strlen( text ) + 1;
			const auto buffer = new ( std::nothrow ) char[ length ];

			if ( buffer )
			{
				std::memcpy( buffer, text, length );
			}

			return buffer;
		}

		[[nodiscard]] const settings::changer::applied_skin* skin_for_def( std::int16_t def_index )
		{
			if ( !def_index )
			{
				return nullptr;
			}

			auto& map = settings::g_changer.skins.for_team( systems::g_local.get().team );
			const auto it = map.find( static_cast< std::int16_t >( def_index ) );

			if ( it == map.end( ) || !it->second.custom_colors )
			{
				return nullptr;
			}

			return &it->second;
		}

		// skin da config pra arma, com ou sem custom colors (o desenho vale sem eles)
		[[nodiscard]] const settings::changer::applied_skin* any_skin_for_def( std::int16_t def_index )
		{
			if ( !def_index ) return nullptr;
			auto& map = settings::g_changer.skins.for_team( systems::g_local.get( ).team );
			const auto it = map.find( def_index );
			return it != map.end( ) ? &it->second : nullptr;
		}

		[[nodiscard]] const settings::changer::applied_skin* selected_glove_skin( )
		{
			auto& map = settings::g_changer.skins.for_team( systems::g_local.get().team );

			for ( const auto& [def_index, skin] : map )
			{
				if ( !skin.custom_colors )
				{
					continue;
				}

				const auto def = g_econ_item_system.find_def( def_index );
				if ( def && def->category == econ_item_system::item_category::glove )
				{
					return &skin;
				}
			}

			return nullptr;
		}

		// ─── tabela offline (paintkit_table.hpp) por nome de kit ────────────
		[[nodiscard]] const pk_table::entry* table_entry( int paint_kit_id )
		{
			if ( !paint_kit_id )
			{
				return nullptr;
			}

			const auto pk = g_econ_item_system.find_paint_kit( paint_kit_id );
			if ( !pk || pk->name.empty( ) )
			{
				return nullptr;
			}

			// tabela ordenada por nome (gerador faz sort)
			const auto begin = std::begin( pk_table::entries );
			const auto end = std::end( pk_table::entries );
			const auto it = std::lower_bound( begin, end, pk->name,
				[ ]( const pk_table::entry& e, const std::string& name ) { return std::strcmp( e.name, name.c_str( ) ) < 0; } );

			return ( it != end && pk->name == it->name ) ? &*it : nullptr;
		}

		// ─── paleta e textura recolorida do pattern ─────────────────────────
		// Tudo que roda em worker conversa com o resto por estes mapas sob
		// mutex. Nada de static local com init dinamico (sem magic statics
		// thread-safe neste build, ver utilities/lazy.hpp).
		enum class job_state : std::uint8_t { idle, running, ready, failed };

		// desenho do usuario que entra no mesmo vtex (skin_paint); rev 0 = nenhum
		struct paint_ref
		{
			std::int16_t def{};
			int kit{};
			std::uint32_t rev{};
		};

		struct pattern_info
		{
			job_state palette_state{ job_state::idle };
			std::vector<recolor::palette_entry> palette{};
			// um build chegou com a paleta ainda sendo lida e saiu sem textura:
			// quando a leitura acaba, a geracao sobe pra ele remontar
			bool build_waiting{};

			// textura: hash da paleta alvo -> resource name PRECACHEADO (pronto
			// pro composite). So entra aqui depois do precache na thread do jogo.
			std::unordered_map<std::uint64_t, std::string> textures{};
			std::string last_ready{}; // ultima textura pronta (fallback durante o drag)

			// pedido mais novo (debounce: so gera depois de 150 ms sem mudar)
			std::vector<std::uint32_t> want_targets{};
			paint_ref want_paint{};
			bool want_recolor{};
			std::uint64_t want_hash{};
			std::chrono::steady_clock::time_point want_time{};
			bool worker_running{};
			std::unordered_set<std::uint64_t> in_flight{}; // gerado, esperando precache
		};

		// arquivo gravado esperando precache na thread do jogo
		struct precache_item
		{
			std::string resource{};   // pattern original (chave de g_patterns)
			std::uint64_t hash{};
			std::string texture{};    // "materials/amphs_pk/<..>.vtex"
		};

		std::mutex g_pattern_mutex{};
		std::unordered_map<std::string, pattern_info> g_patterns{};
		std::vector<precache_item> g_precache_queue{};
		std::deque<std::filesystem::path> g_written_files{};
		std::atomic_uint32_t g_pattern_generation{ 0 };
		std::atomic_uint32_t g_preview_settle_generation{ 0 };
		std::chrono::steady_clock::time_point g_preview_settle_at{}; // so thread do jogo (on_game_frame)
		constexpr auto k_preview_settle = std::chrono::milliseconds{ 350 };
		std::atomic_bool g_output_cleaned{ false };

		constexpr std::size_t k_max_written_files{ 24 };
		constexpr auto k_output_dir = "materials/amphs_pk";

		[[nodiscard]] std::vector<std::uint8_t> read_pattern_file( const std::string& resource )
		{
			// ".vtex" -> chave do indice do VPK (sem extensao)
			auto key = resource;
			if ( key.size( ) > 5 && key.ends_with( ".vtex" ) )
			{
				key.resize( key.size( ) - 5 );
			}

			const auto raw = g_econ_item_system.read_game_file( key );
			std::vector<std::uint8_t> out( raw.size( ) );
			if ( !raw.empty( ) )
			{
				std::memcpy( out.data( ), raw.data( ), raw.size( ) );
			}

			return out;
		}

		void clean_output_dir( )
		{
			if ( g_output_cleaned.exchange( true ) )
			{
				return;
			}

			const auto game = game_path::csgo_directory( );
			if ( !game )
			{
				return;
			}

			std::error_code error;
			const auto dir = *game / k_output_dir;
			if ( !std::filesystem::is_directory( dir, error ) )
			{
				return;
			}

			auto removed{ 0 };
			for ( const auto& entry : std::filesystem::directory_iterator( dir, error ) )
			{
				if ( entry.path( ).extension( ) == ".vtex_c" && std::filesystem::remove( entry.path( ), error ) )
				{
					++removed;
				}
			}

			if ( removed )
			{
				logging::console::print( xs( "[pk colors] cleaned {} old recolored textures" ), removed );
			}
		}

		void start_palette_job( const std::string& resource )
		{
			threadpool::run( [ resource ]( )
				{
					const auto started = std::chrono::steady_clock::now( );
					const auto file = read_pattern_file( resource );

					recolor::image img{};
					recolor::vtex_layout layout{};
					std::vector<recolor::palette_entry> palette;
					const auto ok = !file.empty( ) && recolor::decode_vtex( file, img, layout );
					if ( ok )
					{
						palette = recolor::detect_palette( img );
					}

					const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now( ) - started ).count( );
					auto waiting = false;
					{
						std::lock_guard lock{ g_pattern_mutex };
						auto& info = g_patterns[ resource ];
						info.palette = palette;
						info.palette_state = ( ok && !palette.empty( ) ) ? job_state::ready : job_state::failed;
						waiting = std::exchange( info.build_waiting, false );
					}

					// Skin que ja nasce com cor/desenho salvo (config): o primeiro build
					// passa aqui antes da paleta existir e saia sem textura pra sempre.
					if ( waiting )
					{
						g_pattern_generation.fetch_add( 1, std::memory_order_release );
					}

					logging::console::print( xs( "[pk colors] pattern palette {} ok={} file={} colors={} ms={}" ),
						resource, ok, file.size( ), palette.size( ), ms );
				}, threadpool::job_priority::low );
		}

		constexpr auto k_debounce = std::chrono::milliseconds{ 150 };

		[[nodiscard]] std::string write_texture( const std::string& resource, const std::vector<recolor::palette_entry>& palette,
			const std::vector<std::uint32_t>& targets, std::uint64_t hash, std::size_t& bytes, const paint_ref& paint, bool recolored )
		{
			const auto game = game_path::csgo_directory( );
			const auto file = read_pattern_file( resource );
			recolor::image img{};
			recolor::vtex_layout layout{};

			// so desenho (cores originais) nao precisa de paleta
			if ( !game || ( recolored && palette.empty( ) ) || file.empty( ) || !recolor::decode_vtex( file, img, layout ) )
			{
				return {};
			}

			if ( recolored )
			{
				recolor::apply( img, palette, targets );
			}

			// desenho do usuario POR CIMA da cor final (o recolor nao o repinta)
			if ( paint.rev && !skin_paint::blend_onto( paint.def, paint.kit, img ) && !recolored )
			{
				return {};
			}

			const auto out = recolor::encode_vtex( file, layout, img );

			// nome unico por (pattern, paleta): a identidade do composite
			// muda junto com a cor e nunca reaproveita textura velha
			auto stem = std::filesystem::path( resource ).stem( ).string( );
			if ( stem.size( ) > 48 )
			{
				stem.resize( 48 );
			}

			char name[ 128 ]{};
			std::snprintf( name, sizeof( name ), "%s_%016llx", stem.c_str( ), static_cast< unsigned long long >( hash ) );

			std::error_code error;
			const auto dir = *game / k_output_dir;
			std::filesystem::create_directories( dir, error );
			const auto path = dir / ( std::string( name ) + ".vtex_c" );

			std::ofstream stream( path, std::ios::binary | std::ios::trunc );
			stream.write( reinterpret_cast< const char* >( out.data( ) ), static_cast< std::streamsize >( out.size( ) ) );
			stream.close( );
			if ( stream.fail( ) )
			{
				return {};
			}

			bytes = out.size( );
			std::lock_guard lock{ g_pattern_mutex };
			g_written_files.push_back( path );
			while ( g_written_files.size( ) > k_max_written_files )
			{
				std::filesystem::remove( g_written_files.front( ), error );
				g_written_files.pop_front( );
			}

			return std::string( k_output_dir ) + "/" + name + ".vtex";
		}

		// Um worker por pattern: espera o pedido ficar 150 ms parado (drag do
		// picker), gera SO o mais novo e manda pro precache. Pedidos que chegam
		// durante a geracao substituem o proximo — nunca enfileira cada passo.
		void texture_worker( std::string resource )
		{
			threadpool::run( [ resource ]( )
				{
					clean_output_dir( );

					for ( ;; )
					{
						std::vector<std::uint32_t> targets;
						std::vector<recolor::palette_entry> palette;
						paint_ref paint{};
						auto recolored = false;
						std::uint64_t hash{};
						{
							std::lock_guard lock{ g_pattern_mutex };
							auto& info = g_patterns[ resource ];
							if ( !info.want_hash || info.textures.contains( info.want_hash ) || info.in_flight.contains( info.want_hash ) )
							{
								info.worker_running = false;
								return;
							}

							if ( std::chrono::steady_clock::now( ) - info.want_time < k_debounce )
							{
								hash = 0; // ainda mexendo: espera
							}
							else
							{
								targets = info.want_targets;
								palette = info.palette;
								paint = info.want_paint;
								recolored = info.want_recolor;
								hash = info.want_hash;
								info.in_flight.insert( hash );
							}
						}

						if ( !hash )
						{
							std::this_thread::sleep_for( std::chrono::milliseconds{ 40 } );
							continue;
						}

						const auto started = std::chrono::steady_clock::now( );
						std::size_t bytes{};
						const auto written = write_texture( resource, palette, targets, hash, bytes, paint, recolored );
						const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now( ) - started ).count( );
						logging::console::print( xs( "[pk colors] pattern texture {} -> {} bytes={} ms={} (waiting precache)" ),
							resource, written.empty( ) ? std::string( "FAILED" ) : written, bytes, ms );

						std::lock_guard lock{ g_pattern_mutex };
						if ( written.empty( ) )
						{
							auto& info = g_patterns[ resource ];
							info.in_flight.erase( hash );
							if ( info.want_hash == hash )
							{
								info.want_hash = 0; // nao tenta de novo em loop
							}
						}
						else
						{
							g_precache_queue.push_back( { resource, hash, written } );
						}
					}
				}, threadpool::job_priority::low );
		}

		void request_texture( const std::string& resource, const std::vector<std::uint32_t>& targets, std::uint64_t hash,
			const paint_ref& paint, bool recolored )
		{
			auto start = false;
			{
				std::lock_guard lock{ g_pattern_mutex };
				auto& info = g_patterns[ resource ];
				if ( info.textures.contains( hash ) )
				{
					return;
				}

				if ( info.want_hash != hash )
				{
					info.want_targets = targets;
					info.want_paint = paint;
					info.want_recolor = recolored;
					info.want_hash = hash;
					info.want_time = std::chrono::steady_clock::now( );
				}

				if ( !info.worker_running )
				{
					info.worker_running = true;
					start = true;
				}
			}

			if ( start )
			{
				texture_worker( resource );
			}
		}

		// CBufferString inline (mesmo layout do CResourceName / buffer do
		// precache do skybox e dos presets de material)
		struct resource_buffer
		{
			std::uint32_t length{};
			std::uint32_t flags{ 0xc00000c8 };
			union { std::uintptr_t ptr; std::uint8_t data[ 0xc8 ]; };
			std::uintptr_t unknown{};
			std::uintptr_t type{};
		};

		// Precache SINCRONO na thread do jogo (o composite so le texturas que o
		// resource system ja conhece; arquivo solto escrito em runtime nao e
		// descoberto sozinho). Devolve o ponteiro da textura carregada (0 = falhou).
		[[nodiscard]] std::uintptr_t precache_texture( const std::string& texture )
		{
			const auto init_path = PATTERN( patterns::init_particle_path_buffer );
			const auto precache = PATTERN( patterns::resource_system_precache );
			if ( !init_path || !precache || !addresses::globals::resource_system )
			{
				return 0;
			}

			resource_buffer buffer{};
			memory::call<void>( init_path, &buffer, texture.c_str( ) );
			buffer.type = 'xetv';
			memory::call<void>( precache, addresses::globals::resource_system, &buffer, "" );

			resource_buffer lookup{};
			memory::call<void>( init_path, &lookup, texture.c_str( ) );
			lookup.type = 'xetv';
			const auto binding = memory::call_vfunc<std::uintptr_t>( addresses::globals::resource_system, 79, &lookup, 0ll );
			return binding ? memory::safe_read<std::uintptr_t>( binding ).value_or( 0 ) : 0;
		}

		// ─── kits standalone: exposed_params escreve DEPOIS do econ_instance ──
		// 322 kits do pak01 (sem include do _shared_paint_generic) tem um
		// container "exposed_params" com g_tPattern/g_vColorN do proprio kit,
		// copiado (COPY_MATCHING_KEYS) depois do econ_instance onde entram as
		// nossas loose vars — o kit sobrescrevia a nossa cor/textura. O executor
		// de mutators do composite (patterns::composite_mutator_execute) e
		// hookado: logo apos o COPY_MATCHING_KEYS de "exposed_params", roda o
		// MESMO mutator nativo de novo com fonte "econ_instance" (mutator falso
		// so com os campos que o case 1 le). As chaves do econ_instance e do
		// exposed_params sao disjuntas em todos os 322 kits (conferido no pak01),
		// entao pra quem nao usa custom colors o re-merge e identico; mesmo
		// assim so liga depois do primeiro build com override nosso.
		std::atomic_bool g_standalone_override_used{ false };
		std::atomic_int g_standalone_override_logs{ 12 };

		[[nodiscard]] std::optional<float> item_wear( std::uintptr_t item_view )
		{
			const auto table = memory::safe_read<std::uintptr_t>( item_view );
			if ( !table || !*table )
			{
				return std::nullopt;
			}

			const auto getter = memory::safe_read<std::uintptr_t>( *table + 0x28 );
			if ( !getter || !*getter )
			{
				return std::nullopt;
			}

			// The same native GetWear call used at both verified glove midhooks.
			return memory::call<float>( *getter, item_view, 0.f );
		}

		// Um log por mudanca real (def/kit/cores/mecanismo), nao por build.
		std::mutex g_log_mutex{};
		std::unordered_map<std::uint64_t, std::uint64_t> g_log_last{};

		[[nodiscard]] bool log_changed( std::uint64_t key, std::uint64_t signature )
		{
			std::lock_guard lock{ g_log_mutex };
			if ( g_log_last.size( ) > 512 )
			{
				g_log_last.clear( );
			}

			auto [it, inserted] = g_log_last.try_emplace( key, signature );
			if ( !inserted && it->second == signature )
			{
				return false;
			}

			it->second = signature;
			return true;
		}

	} // namespace

	std::uint32_t paintkit_colors::pattern_generation( )
	{
		return g_pattern_generation.load( std::memory_order_acquire );
	}

	std::uint32_t paintkit_colors::preview_generation( )
	{
		return g_pattern_generation.load( std::memory_order_acquire ) + g_preview_settle_generation.load( std::memory_order_acquire );
	}

	void paintkit_colors::invalidate( )
	{
		g_pattern_generation.fetch_add( 1, std::memory_order_release );
	}

	namespace {
		struct pixels_entry
		{
			job_state state{ job_state::idle };
			std::shared_ptr<const recolor::image> image{};
		};

		std::mutex g_pixels_mutex{};
		std::unordered_map<std::string, pixels_entry> g_pixels{};

		// qualquer tamanho -> size x size (media por area na reducao, bilinear na ampliacao)
		[[nodiscard]] recolor::image fit_square( const recolor::image& src, int size )
		{
			if ( src.w >= size && src.h >= size && src.w % size == 0 && src.h % size == 0 )
			{
				return recolor::downsample( src, size, size );
			}

			recolor::image out{ size, size, std::vector<std::uint8_t>( static_cast< std::size_t >( size ) * size * 4 ) };
			for ( auto y = 0; y < size; ++y )
			{
				const auto v = std::clamp( ( static_cast< float >( y ) + 0.5f ) * static_cast< float >( src.h ) / static_cast< float >( size ) - 0.5f, 0.0f, static_cast< float >( src.h - 1 ) );
				const auto y0 = static_cast< int >( v ), y1 = std::min( y0 + 1, src.h - 1 );
				const auto wy = v - static_cast< float >( y0 );
				for ( auto x = 0; x < size; ++x )
				{
					const auto u = std::clamp( ( static_cast< float >( x ) + 0.5f ) * static_cast< float >( src.w ) / static_cast< float >( size ) - 0.5f, 0.0f, static_cast< float >( src.w - 1 ) );
					const auto x0 = static_cast< int >( u ), x1 = std::min( x0 + 1, src.w - 1 );
					const auto wx = u - static_cast< float >( x0 );
					const auto* p00 = src.rgba.data( ) + ( static_cast< std::size_t >( y0 ) * src.w + x0 ) * 4;
					const auto* p01 = src.rgba.data( ) + ( static_cast< std::size_t >( y0 ) * src.w + x1 ) * 4;
					const auto* p10 = src.rgba.data( ) + ( static_cast< std::size_t >( y1 ) * src.w + x0 ) * 4;
					const auto* p11 = src.rgba.data( ) + ( static_cast< std::size_t >( y1 ) * src.w + x1 ) * 4;
					auto* dst = out.rgba.data( ) + ( static_cast< std::size_t >( y ) * size + x ) * 4;
					for ( auto c = 0; c < 4; ++c )
					{
						const auto top = static_cast< float >( p00[ c ] ) * ( 1.0f - wx ) + static_cast< float >( p01[ c ] ) * wx;
						const auto bottom = static_cast< float >( p10[ c ] ) * ( 1.0f - wx ) + static_cast< float >( p11[ c ] ) * wx;
						dst[ c ] = static_cast< std::uint8_t >( top * ( 1.0f - wy ) + bottom * wy + 0.5f );
					}
				}
			}
			return out;
		}
	} // namespace

	int paintkit_colors::pattern_pixels( int paint_kit_id, int size, std::shared_ptr<const recolor::image>& out )
	{
		const auto entry = table_entry( paint_kit_id );
		if ( !entry || entry->glove || !entry->pattern || size < 16 || size > 4096 )
		{
			return 0;
		}

		const std::string resource{ entry->pattern };
		const auto key = resource + '#' + std::to_string( size );
		{
			std::lock_guard lock{ g_pixels_mutex };
			auto& slot = g_pixels[ key ];
			if ( slot.state == job_state::ready )
			{
				out = slot.image;
				return 2;
			}
			if ( slot.state == job_state::running ) return 1;
			if ( slot.state == job_state::failed ) return 3;
			slot.state = job_state::running;
		}

		threadpool::run( [ resource, key, size ]( )
			{
				const auto file = read_pattern_file( resource );
				recolor::image img{};
				recolor::vtex_layout layout{};
				std::shared_ptr<const recolor::image> result{};
				if ( !file.empty( ) && recolor::decode_vtex( file, img, layout ) && img.w > 0 && img.h > 0 )
				{
					auto fitted = fit_square( img, size );
					// o alpha do pattern e mascara do shader, nao transparencia: o editor mostra a cor
					for ( std::size_t i = 3; i < fitted.rgba.size( ); i += 4 ) fitted.rgba[ i ] = 255;
					result = std::make_shared<const recolor::image>( std::move( fitted ) );
				}

				std::lock_guard lock{ g_pixels_mutex };
				// so o ultimo pattern aberto fica na memoria (4 MB cada)
				for ( auto it = g_pixels.begin( ); it != g_pixels.end( ); )
				{
					it = ( it->first != key && it->second.state != job_state::running ) ? g_pixels.erase( it ) : std::next( it );
				}
				auto& slot = g_pixels[ key ];
				slot.image = result;
				slot.state = result ? job_state::ready : job_state::failed;
			}, threadpool::job_priority::low );

		return 1;
	}

	paintkit_colors::layout paintkit_colors::layout_for( std::int16_t def_index, int paint_kit_id )
	{
		layout out{};
		const auto entry = table_entry( paint_kit_id );
		const auto def = g_econ_item_system.find_def( def_index );
		const auto is_glove = def && def->category == econ_item_system::item_category::glove;

		if ( !entry )
		{
			// kit fora da tabela (novo pos-update ou vanilla): comportamento antigo,
			// 4 cores (slots nas armas, 8 canais = 4 cores repetidas nas luvas)
			if ( !paint_kit_id )
			{
				out.mechanism = "no paint kit";
				return out;
			}

			out.count = 4;
			for ( auto i = 0; i < 4; ++i )
			{
				out.kind[ i ] = is_glove ? picker_kind::glove : picker_kind::slot;
				out.index[ i ] = static_cast< std::uint8_t >( i );
				out.defaults[ i ] = 0xFFFFFFFE;
			}

			out.mechanism = is_glove ? "glove channels (kit not in table)" : "g_vColor0..3 (kit not in table)";
			return out;
		}

		out.known = true;
		out.standalone = entry->standalone != 0;

		if ( entry->glove )
		{
			for ( auto i = 0; i < entry->channel_count && out.count < k_max; ++i )
			{
				out.kind[ out.count ] = picker_kind::glove;
				out.index[ out.count ] = entry->channels[ i ];
				out.defaults[ out.count ] = entry->channel_defaults[ i ];
				++out.count;
			}

			out.mechanism = entry->glove == 2 ? "glove g_vIdNColor (volatile)" : "glove g_vColorTintN";
			return out;
		}

		for ( auto i = 0; i < entry->slot_count && out.count < k_max; ++i )
		{
			out.kind[ out.count ] = picker_kind::slot;
			out.index[ out.count ] = static_cast< std::uint8_t >( i );
			out.defaults[ out.count ] = entry->slots[ i ];
			++out.count;
		}

		if ( entry->pattern )
		{
			out.pattern = entry->pattern;
			const std::string resource{ entry->pattern };

			auto start = false;
			{
				std::lock_guard lock{ g_pattern_mutex };
				auto& info = g_patterns[ resource ];
				if ( info.palette_state == job_state::idle )
				{
					info.palette_state = job_state::running;
					start = true;
				}

				if ( info.palette_state == job_state::running )
				{
					out.pending = true;
				}
				else if ( info.palette_state == job_state::ready )
				{
					for ( std::size_t i = 0; i < info.palette.size( ) && out.count < k_max; ++i )
					{
						out.kind[ out.count ] = picker_kind::pattern;
						out.index[ out.count ] = static_cast< std::uint8_t >( i );
						out.defaults[ out.count ] = info.palette[ i ].color;
						++out.count;
					}
				}
			}

			if ( start )
			{
				start_palette_job( resource );
			}
		}

		out.mechanism = entry->pattern
			? ( entry->slot_count ? "g_vColor slots + pattern recolor" : "pattern recolor (custom paint)" )
			: ( entry->standalone ? "g_vColor slots (standalone kit, econ re-apply)" : "g_vColor slots (loose vars)" );
		return out;
	}

	paintkit_colors::glove_palette paintkit_colors::glove_palette_for( int paint_kit_id, const std::uint32_t* colors, int count )
	{
		glove_palette out{};
		const auto entry = table_entry( paint_kit_id );

		if ( !entry || !entry->glove )
		{
			// fora da tabela: 8 canais com as 4 primeiras cores repetidas (antigo)
			for ( auto c = 0; c < 8; ++c )
			{
				const auto value = colors[ c % std::min( count, 4 ) ];
				if ( value != k_unset )
				{
					out.color[ c ] = value;
					out.mask |= static_cast< std::uint8_t >( 1u << c );
				}
			}

			return out;
		}

		for ( auto i = 0; i < entry->channel_count && i < count; ++i )
		{
			const auto channel = entry->channels[ i ];
			if ( colors[ i ] == k_unset || channel > 7 )
			{
				continue;
			}

			out.color[ channel ] = colors[ i ];
			out.mask |= static_cast< std::uint8_t >( 1u << channel );
		}

		return out;
	}

	namespace {

		hooking::mid g_mid_regen{};
		hooking::mid g_mid_weapon{};
		hooking::mid g_mid_glove{};
		hooking::mid g_mid_glove_fp{};

		static constexpr const char* k_weapon_names[ 4 ]{ "g_vColor0", "g_vColor1", "g_vColor2", "g_vColor3" };

		bool append_loose( void* vec, std::uint8_t* storage )
		{
			const auto append = PATTERN( patterns::composite_material_append );
			if ( !vec || !append )
			{
				return false;
			}

			memory::call< void >( append, vec, storage );
			return true;
		}

		bool append_color4( void* vec, const char* name, std::uint32_t color )
		{
			alignas( 16 ) std::uint8_t storage[ paintkit_colors::k_loose_var_size ]{};

			const auto dup = tier0_dup( name );
			if ( !dup )
			{
				return false;
			}

			*reinterpret_cast< char** >( storage + paintkit_colors::k_offset_name ) = dup;
			*reinterpret_cast< std::int32_t* >( storage + paintkit_colors::k_offset_type ) = paintkit_colors::k_var_type_color4;
			*reinterpret_cast< std::uint32_t* >( storage + paintkit_colors::k_offset_color ) = color;

			return append_loose( vec, storage );
		}

		// LOOSE_VARIABLE_TYPE_RESOURCE_TEXTURE (13), mesmo formato do g_tPattern
		// que os kits standalone trazem no exposed_params. Os dois CResourceName
		// (0x98 e 0x180) recebem o init do ctor nativo (sub_180782190: len 0,
		// flags 0xC00000C8 = buffer inline de 200) e o runtime path e preenchido
		// pelo CResourceName::Set do client (sub_181979530: (this, name, 'vtex')),
		// o mesmo que o loop de resolucao de texturas dos composites chama.
		bool append_texture( void* vec, const char* name, const char* resource )
		{
			const auto set_resource_name = PATTERN( patterns::resource_name_set );
			if ( !set_resource_name )
			{
				return false;
			}

			alignas( 16 ) std::uint8_t storage[ paintkit_colors::k_loose_var_size ]{};

			const auto dup = tier0_dup( name );
			if ( !dup )
			{
				return false;
			}

			*reinterpret_cast< char** >( storage + paintkit_colors::k_offset_name ) = dup;
			*reinterpret_cast< std::int32_t* >( storage + paintkit_colors::k_offset_type ) = paintkit_colors::k_var_type_texture;
			*reinterpret_cast< std::uint32_t* >( storage + paintkit_colors::k_offset_resource_material + paintkit_colors::k_resource_name_flags ) = paintkit_colors::k_resource_name_inline;
			*reinterpret_cast< std::uint32_t* >( storage + paintkit_colors::k_offset_texture_runtime + paintkit_colors::k_resource_name_flags ) = paintkit_colors::k_resource_name_inline;
			*reinterpret_cast< std::int32_t* >( storage + paintkit_colors::k_offset_texture_type ) = paintkit_colors::k_texture_type_color;

			constexpr std::uint32_t k_vtex{ 'v' | ( 't' << 8 ) | ( 'e' << 16 ) | ( 'x' << 24 ) };
			const auto set_ok = memory::call<bool>( set_resource_name, storage + paintkit_colors::k_offset_texture_runtime, resource, k_vtex );

			{
				// uma linha por textura: o CResourceName ficou com o nome e o handle?
				static constexpr std::size_t k_rn = paintkit_colors::k_offset_texture_runtime;
				const auto flags = *reinterpret_cast< std::uint32_t* >( storage + k_rn + 4 );
				char stored[ 128 ]{};
				const char* text = ( flags & 0x40000000 ) ? reinterpret_cast< const char* >( storage + k_rn + 8 ) : *reinterpret_cast< const char** >( storage + k_rn + 8 );
				if ( text )
				{
					(void) memory::safe_string( text, stored, sizeof( stored ) );
				}

				if ( log_changed( 0xA11CE5ull ^ std::hash<std::string>{ }( resource ), 1 ) )
				{
					logging::console::print( xs( "[pk colors] g_tPattern loose var set_ok={} name='{}' flags={:#x} id={:#x} handle={:#x}" ),
						set_ok, stored, flags, *reinterpret_cast< std::uint64_t* >( storage + k_rn + 0xD0 ), *reinterpret_cast< std::uint64_t* >( storage + k_rn + 0xD8 ) );
				}
			}

			return append_loose( vec, storage );
		}

        hooking::jmp g_jmp_param_resolve{};

        void publish_glove(std::uintptr_t item_view, const settings::changer::applied_skin& skin) {
            const auto wear=item_wear(item_view);
            if (!wear) return;
            const auto palette=paintkit_colors::glove_palette_for(skin.paint_kit_id,skin.colors,settings::changer::applied_skin::k_max_colors);
            g_glove_tints.publish(*wear,palette.color,palette.mask);
            if (g_glove_trace_remaining.load(std::memory_order_relaxed)>0)
                logging::console::print(xs("[glove tint] composite view={:#x} wear={} bits={:#x} mask={:#x}"),
                    item_view,*wear,std::bit_cast<std::uint32_t>(*wear),palette.mask);
        }

        // Valor cru de uma float param do material (vetor de params em
        // material+0x20: count em +0, entries em +8, stride 0x40). Nunca usar o
        // valor resolvido: o shader aplica pow/gamma no wear.
        std::optional<float> source_float_param(std::uintptr_t material, const char* wanted) {
            const auto params=memory::safe_read<std::uintptr_t>(material+0x20);
            if (!params || *params<0x18) return {};
            int count{};std::uintptr_t entries{};
            if (!systems::materials::read_kv_table(*params-0x18,count,entries)) return {};
            for (int i=0;i<count;++i) {
                const auto entry=entries+static_cast<std::uintptr_t>(i)*0x40;
                char name[128]{};
                if (systems::materials::read_kv_name(entry,name,sizeof(name)) &&
                    std::strcmp(name,wanted)==0)
                    return memory::safe_read<float>(entry);
            }
            return {};
        }

        // Um log por material novo (o resolver roda em threads de resource).
        std::mutex g_resolve_log_mutex{};
        std::array<std::uintptr_t,64> g_resolve_logged{};
        std::size_t g_resolve_log_next{};

        [[nodiscard]] bool first_log_for(std::uintptr_t material, std::uintptr_t tag) {
            const auto key=material^(tag<<1);
            std::lock_guard lock{g_resolve_log_mutex};
            if (std::find(g_resolve_logged.begin(),g_resolve_logged.end(),key)!=g_resolve_logged.end()) return false;
            g_resolve_logged[g_resolve_log_next++%g_resolve_logged.size()]=key;
            return true;
        }

        std::uint8_t __fastcall on_material_param_resolve(
            std::uintptr_t context, std::uintptr_t state, std::uintptr_t source,
            std::uintptr_t var_desc, std::uintptr_t in, std::uintptr_t out,
            std::int32_t count, std::uintptr_t material, std::uint64_t limits,
            std::uintptr_t expressions, std::uintptr_t variable) {

            // Native caller at materialsystem2+0x2f7df writes seven stack args
            // at rsp+0x20..0x50 before CALL. No extra options argument precedes in.
            // Preserve the packed bounds and both trailing context pointers even
            // for unrelated shaders: the original resolver consumes all eleven.
            const auto ok=g_jmp_param_resolve.call<std::uint8_t>(context,state,source,var_desc,in,out,count,material,limits,expressions,variable);
            if (!ok || !out || !var_desc || !material) return ok;
            char name[128]{};
            if (!memory::safe_string(reinterpret_cast<const char*>(var_desc),name,sizeof(name))) return ok;
            const auto length=std::strlen(name);

            if (count<3 || count>4) return ok;

            // Legacy gloves (gloves/paints/*.vmat): g_vColorTint1..8.
            // volatile_02 gloves (workshop glove_compositor.vmat, F_TINT_ID=1 and
            // F_BACKWARDS_COMPATIBILITY=1): the shader reads g_vId1Color..8 instead
            // and never g_vColorTint in that combo. Only rgb is replaced; the 4th
            // component of g_vIdNColor keeps the kit's own value.
            int channel=-1;
            bool id_color=false;
            if (length==13 && std::strncmp(name,"g_vColorTint",12)==0 && name[12]>='1' && name[12]<='8')
                channel=name[12]-'1';
            else if (length==11 && std::strncmp(name,"g_vId",5)==0 && name[5]>='1' && name[5]<='8'
                && std::strcmp(name+6,"Color")==0) {
                channel=name[5]-'1';
                id_color=true;
            }
            if (channel<0) return ok;
            const auto wear=source_float_param(material,"g_fWearProgress");
            const auto matched=g_glove_tints.observe(material,wear.value_or(-1.f));
            const auto tint=g_glove_tints.tint(material,channel);
            if (channel==0 && g_glove_trace_remaining.load(std::memory_order_relaxed)>0
                && g_glove_trace_remaining.fetch_sub(1,std::memory_order_relaxed)>0)
                logging::console::print(xs("[glove tint] resolve material={:#x} input_wear={} bits={:#x} matched={} rgb={}/{}/{}"),
                    material,wear.value_or(-1.f),std::bit_cast<std::uint32_t>(wear.value_or(-1.f)),matched,
                    tint ? (*tint)[0] : -1.f,tint ? (*tint)[1] : -1.f,tint ? (*tint)[2] : -1.f);
            if (tint) {
                (void)memory::safe_write(out,*tint);
                if (first_log_for(material,2))
                    logging::console::print(xs("[pk colors] glove resolve material={:#x} via {} channel={} wear={}"),
                        material,id_color ? "g_vIdNColor (volatile_02)" : "g_vColorTintN (legacy)",channel+1,wear.value_or(-1.f));
            }
            return ok;
        }

        hooking::jmp g_jmp_mutator{};

        constexpr std::size_t k_mutator_enabled{0x0};
        constexpr std::size_t k_mutator_type{0x4};
        constexpr std::size_t k_mutator_copy_src{0x48};
        constexpr std::size_t k_mutator_buffer{0x400}; // >= m_vecConditions (0x378) + CUtlVector
        constexpr int k_mutator_copy_matching_keys{1};
        constexpr std::size_t k_instance_container_count{0x30};
        constexpr std::size_t k_instance_containers{0x38};
        constexpr std::size_t k_container_stride{0x138};
        constexpr std::size_t k_container_alias{0xF0};

        // ── diagnostico KV3 (le o KV que o composite REALMENTE usa) ──────────
        // layout (client sub_1819B8030/7BD0/9E00): byte0>>2 = tipo (9 tabela,
        // 6/38 string, 22 string inline); tabela: +8 -> {+4 nKeys?, +0x10 count,
        // +0x15 heap flag, +0x18 membros}. Nome do membro via engine.
        [[nodiscard]] int kv_count(std::uintptr_t kv) {
            const auto head=memory::safe_read<std::uint8_t>(kv).value_or(0);
            if (((head>>2)&0xF)!=9) return 0;
            const auto table=memory::safe_read<std::uintptr_t>(kv+8).value_or(0);
            return table ? memory::safe_read<std::int32_t>(table+0x10).value_or(0) : 0;
        }
        [[nodiscard]] std::uintptr_t kv_value(std::uintptr_t kv, int i) {
            const auto table=memory::safe_read<std::uintptr_t>(kv+8).value_or(0);
            if (!table) return 0;
            const auto count=memory::safe_read<std::int32_t>(table+0x10).value_or(0);
            if (i<0 || i>=count) return 0;
            auto members=table+0x18;
            if (memory::safe_read<std::uint8_t>(table+0x15).value_or(0)) members=memory::safe_read<std::uintptr_t>(members).value_or(0);
            if (!members) return 0;
            const auto stride=(static_cast<std::uint64_t>(4*memory::safe_read<std::uint32_t>(table+4).value_or(0))+7)&~7ull;
            return memory::safe_read<std::uintptr_t>(members+stride+static_cast<std::size_t>(i)*8).value_or(0);
        }
        [[nodiscard]] std::string kv_name(std::uintptr_t kv, int i) {
            const auto fn=PATTERN(patterns::kv3_member_name);
            if (!fn) return {};
            const auto name=memory::call<const char*>(fn,kv,i);
            char buf[96]{};
            return name && memory::safe_string(name,buf,sizeof(buf)) ? std::string(buf) : std::string{};
        }
        [[nodiscard]] std::string kv_describe(std::uintptr_t v) {
            if (!v) return "null";
            const auto head=memory::safe_read<std::uint64_t>(v).value_or(0);
            const auto type=static_cast<std::uint8_t>(head>>2);
            char buf[160]{};
            if (((type-6)&0xDF)==0) {
                const auto str=memory::safe_read<std::uintptr_t>(v+8).value_or(0);
                char text[128]{};
                if (str) (void)memory::safe_string(reinterpret_cast<const char*>(str),text,sizeof(text));
                std::snprintf(buf,sizeof(buf),"str'%s'",text);
                return buf;
            }
            if (type==22) {
                char text[16]{};
                (void)memory::safe_string(reinterpret_cast<const char*>(v+8),text,sizeof(text));
                std::snprintf(buf,sizeof(buf),"str'%s'",text);
                return buf;
            }
            const auto data=memory::safe_read<std::uint64_t>(v+8).value_or(0);
            const auto f=data>0x10000 ? memory::safe_read<std::array<float,4>>(data) : std::nullopt;
            if (f) std::snprintf(buf,sizeof(buf),"t%u raw=%016llx ptr->[%.3f %.3f %.3f %.3f]",type,static_cast<unsigned long long>(data),(*f)[0],(*f)[1],(*f)[2],(*f)[3]);
            else std::snprintf(buf,sizeof(buf),"t%u raw=%016llx",type,static_cast<unsigned long long>(data));
            return buf;
        }
        [[nodiscard]] bool kv_has_our_keys(std::uintptr_t kv) {
            const auto count=kv_count(kv);
            for (int i=0;i<count && i<128;++i) {
                const auto n=kv_name(kv,i);
                if (n.starts_with("g_vColor") || n=="g_tPattern") return true;
            }
            return false;
        }
        [[nodiscard]] std::string kv_dump(std::uintptr_t kv, bool only_interesting) {
            std::string out;
            const auto count=kv_count(kv);
            for (int i=0;i<count && i<128;++i) {
                const auto n=kv_name(kv,i);
                if (only_interesting && !(n.starts_with("g_vColor") || n=="g_tPattern" || n=="Shader" || n=="g_flWearAmount")) continue;
                out+=n+"="+kv_describe(kv_value(kv,i))+"; ";
            }
            return out;
        }

        std::atomic_int g_kv_diag_logs{160};
        std::mutex g_kv_diag_mutex{};
        std::array<std::uintptr_t,64> g_kv_diag_instances{};
        std::size_t g_kv_diag_next{};

        // inject_at arma um orcamento quando um build leva override nosso: as
        // proximas instancias de composite sao logadas MESMO que as nossas
        // chaves nao tenham chegado no econ_instance (e justamente o que se quer
        // descobrir). Instancia com chave nossa sempre conta.
        std::atomic_int g_kv_diag_budget{0};

        [[nodiscard]] bool diag_instance(std::uintptr_t instance, std::uintptr_t econ_kv, bool& first) {
            first=false;
            if (g_kv_diag_logs.load(std::memory_order_relaxed)<=0 || !econ_kv) return false;
            std::lock_guard lock{g_kv_diag_mutex};
            if (std::find(g_kv_diag_instances.begin(),g_kv_diag_instances.end(),instance)!=g_kv_diag_instances.end()) return true;
            if (!kv_has_our_keys(econ_kv)) {
                if (g_kv_diag_budget.load(std::memory_order_relaxed)<=0) return false;
                g_kv_diag_budget.fetch_sub(1,std::memory_order_relaxed);
            }
            g_kv_diag_instances[g_kv_diag_next++%g_kv_diag_instances.size()]=instance;
            first=true;
            return true;
        }

        [[nodiscard]] std::uintptr_t container_kv(std::uintptr_t instance, const char* alias) {
            const auto count=memory::safe_read<std::int32_t>(instance+k_instance_container_count).value_or(0);
            const auto data=memory::safe_read<std::uintptr_t>(instance+k_instance_containers).value_or(0);
            if (count<=0 || count>64 || !data) return 0;
            for (int i=0;i<count;++i) {
                const auto c=data+static_cast<std::size_t>(i)*k_container_stride;
                const auto name=memory::safe_read<std::uintptr_t>(c+k_container_alias).value_or(0);
                char buf[64]{};
                if (!name || !memory::safe_string(reinterpret_cast<const char*>(name),buf,sizeof(buf)) || _stricmp(buf,alias)!=0) continue;
                if (!memory::safe_read<std::int32_t>(c+0x120).value_or(0)) return 0;
                return memory::safe_read<std::uintptr_t>(c+0x128).value_or(0);
            }
            return 0;
        }

        void diag_log(const char* fmt_tag, std::uintptr_t instance, const std::string& text) {
            if (g_kv_diag_logs.fetch_sub(1,std::memory_order_relaxed)<=0) return;
            logging::console::print(xs("[pk colors] kv {} inst={:#x}: {}"),fmt_tag,instance,text);
        }

        char __fastcall on_mutator_execute(std::uintptr_t mutator, std::uintptr_t target_kv, std::uintptr_t instance, std::uintptr_t extra) {
            const auto result=g_jmp_mutator.call<char>(mutator,target_kv,instance,extra);
            if (!mutator || !target_kv || !instance) return result;
            if (!memory::safe_read<std::uint8_t>(mutator+k_mutator_enabled).value_or(0)) return result;
            const auto type=memory::safe_read<std::int32_t>(mutator+k_mutator_type).value_or(-1);

            // diagnostico: so instancias cujo econ_instance carrega chaves nossas
            const auto econ_kv=container_kv(instance,"econ_instance");
            bool first{};
            const auto diag=econ_kv && diag_instance(instance,econ_kv,first);
            if (diag && first) diag_log("econ_instance(src)",instance,kv_dump(econ_kv,false));
            if (diag && type==5) {
                char param[64]{}, initial[64]{};
                const auto p=memory::safe_read<std::uintptr_t>(mutator+0x2F0).value_or(0);
                const auto c=memory::safe_read<std::uintptr_t>(mutator+0x2F8).value_or(0);
                if (p) (void)memory::safe_string(reinterpret_cast<const char*>(p),param,sizeof(param));
                if (c) (void)memory::safe_string(reinterpret_cast<const char*>(c),initial,sizeof(initial));
                diag_log("generate",instance,std::string("target=")+param+" initial="+initial+" -> texgen "+kv_dump(target_kv,true));
            }

            if (type!=k_mutator_copy_matching_keys) return result;
            const auto src=memory::safe_read<std::uintptr_t>(mutator+k_mutator_copy_src).value_or(0);
            char name[64]{};
            if (!src || !memory::safe_string(reinterpret_cast<const char*>(src),name,sizeof(name))) return result;

            if (diag && _stricmp(name,"econ_instance")==0)
                diag_log("after copy econ_instance",instance,kv_dump(target_kv,true));

            if (!g_standalone_override_used.load(std::memory_order_relaxed) || _stricmp(name,"exposed_params")!=0) return result;
            if (!econ_kv) return result;

            // mutator falso: enabled, COPY_MATCHING_KEYS, fonte econ_instance,
            // sem condicoes (m_vecConditions zerado)
            alignas(16) std::uint8_t fake[k_mutator_buffer]{};
            fake[k_mutator_enabled]=1;
            *reinterpret_cast<std::int32_t*>(fake+k_mutator_type)=k_mutator_copy_matching_keys;
            static constexpr char k_econ_instance[]="econ_instance";
            *reinterpret_cast<const char**>(fake+k_mutator_copy_src)=k_econ_instance;
            (void)g_jmp_mutator.call<char>(reinterpret_cast<std::uintptr_t>(fake),target_kv,instance,extra);

            if (diag) diag_log("after exposed_params + econ re-apply",instance,kv_dump(target_kv,true));
            else if (g_standalone_override_logs.load(std::memory_order_relaxed)>0
                && g_standalone_override_logs.fetch_sub(1,std::memory_order_relaxed)>0)
                logging::console::print(xs("[pk colors] standalone kit: econ_instance re-applied after exposed_params (instance={:#x} kv={:#x})"),instance,target_kv);
            return result;
        }

		// Os sites entregam o vetor num offset do rsp ORIGINAL e o item view num
		// registrador diferente. Offsets/registradores validados no IDA na build de
		// 2026-08-05 — ⚠️ no BuildModern desta build o item view esta em R13
		// (no amphs era R15: `49 8B CF` virou `49 8B CD`).
		// Update de 2026-09-22: nos sites weapon/glove_fp o vetor desceu de rsp+0x38
		// pra rsp+0x30 (item view segue em R13); regen/glove nao mudaram.
		void __fastcall on_regen( hooking::mid_context& ctx )
		{

			// 1.41.8.8: hook em `lea rcx,[rbp-0x30]` antes do append de g_flWearAmount;
			// o vetor de loose vars passou de rsp+0x20 pra rbp-0x30 (frame via rbp).
			g_paintkit_colors.inject_at( reinterpret_cast< void* >( ctx.rbp - 0x30 ), ctx.rdi );
		}

		void __fastcall on_weapon( hooking::mid_context& ctx )
		{

			g_paintkit_colors.inject_at( reinterpret_cast< void* >( ctx.rsp + 0x30 ), ctx.r13 );
		}

		void __fastcall on_glove( hooking::mid_context& ctx )
		{

			// 1.41.9.0: item view saiu de r14 pra rdi (pattern ancora no mov rcx,rdi).
			g_paintkit_colors.inject_at( reinterpret_cast< void* >( ctx.rsp + 0x40 ), ctx.rdi, true );
		}

		void __fastcall on_glove_fp( hooking::mid_context& ctx )
		{

			g_paintkit_colors.inject_at( reinterpret_cast< void* >( ctx.rsp + 0x30 ), ctx.r13, true );
		}

	} // namespace

	void paintkit_colors::on_game_frame( )
	{
		std::vector<precache_item> items;
		{
			std::lock_guard lock{ g_pattern_mutex };
			items.swap( g_precache_queue );
		}

		for ( const auto& item : items )
		{
			const auto started = std::chrono::steady_clock::now( );
			const auto texture = precache_texture( item.texture );
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now( ) - started ).count( );
			logging::console::print( xs( "[pk colors] precache {} -> texture={:#x} ms={}" ), item.texture, texture, ms );

			{
				std::lock_guard lock{ g_pattern_mutex };
				auto& info = g_patterns[ item.resource ];
				info.in_flight.erase( item.hash );
				if ( texture )
				{
					if ( info.textures.size( ) >= 32 )
					{
						info.textures.clear( );
					}

					info.textures[ item.hash ] = item.texture;
					info.last_ready = item.texture;
				}
				else if ( info.want_hash == item.hash )
				{
					info.want_hash = 0;
				}
			}

			if ( texture )
			{
				g_pattern_generation.fetch_add( 1, std::memory_order_release );
				g_preview_settle_at = std::chrono::steady_clock::now( ) + k_preview_settle;
			}
		}

		if ( g_preview_settle_at.time_since_epoch( ).count( ) != 0 && std::chrono::steady_clock::now( ) >= g_preview_settle_at )
		{
			g_preview_settle_at = {};
			g_preview_settle_generation.fetch_add( 1, std::memory_order_release );
		}
	}

    void paintkit_colors::clear_glove_palettes() {
        g_glove_tints.clear();
    }

	void paintkit_colors::install( )
	{
		if ( this->m_installed )
		{
			return;
		}

		this->m_installed = true;

		struct site
		{
			hooking::mid* hook;
			std::uintptr_t base;
			std::size_t offset;
			hooking::mid::handler_t handler;
		};

		// offsets somados ao match: ver comentario das patterns
		const site sites[]
		{
			{ &g_mid_regen,     PATTERN( patterns::pk_anchor_regen ),     9,  &on_regen    },
			{ &g_mid_weapon,    PATTERN( patterns::pk_anchor_weapon ),    43, &on_weapon   },
			{ &g_mid_glove,     PATTERN( patterns::pk_anchor_glove ),     17, &on_glove    },
			{ &g_mid_glove_fp,  PATTERN( patterns::pk_anchor_glove_fp ),  45, &on_glove_fp },
		};

		for ( const auto& s : sites )
		{
			if ( !s.base )
			{
				continue;
			}

			const auto anchor = reinterpret_cast< void* >( s.base + s.offset );

			if ( s.hook->create( anchor, s.handler ) )
			{
				s.hook->enable( );
			}
		}

		if ( const auto target = PATTERN( patterns::composite_mutator_execute ) )
		{
			const auto ok = g_jmp_mutator.create( reinterpret_cast< void* >( target ), reinterpret_cast< void* >( &on_mutator_execute ) );
			if ( ok )
			{
				g_jmp_mutator.enable( );
			}

			logging::console::print( xs( "[pk colors] mutator executor hook @ {:#x} ok={}" ), target, ok );
		}
		else
		{
			logging::console::print( xs( "[pk colors] pattern composite_mutator_execute NAO encontrada (kits standalone sem override)" ) );
		}

		// resolve aqui (thread de init) pra o call site do inject ja ter cache
		logging::console::print( xs( "[pk colors] resource_name_set @ {:#x}, table entries={}" ),
			PATTERN( patterns::resource_name_set ), std::size( pk_table::entries ) );

		// Glove tint: detour normal (prologo, com trampoline) na resolucao de
		// material param do materialsystem2. A licao de nao hookar prologo vale
		// pras funcoes de COMPOSITE do client.dll — esta e outra funcao, em outro
		// modulo, e o jmp preserva a chamada original via trampoline.
		if ( const auto target = PATTERN( patterns::msys_material_variable_resolve ) )
		{
			if ( g_jmp_param_resolve.create(
				reinterpret_cast< void* >( target ),
				reinterpret_cast< void* >( &on_material_param_resolve ) ) )
			{
				g_jmp_param_resolve.enable( );
				logging::console::print( xs( "[glove tint] hook criado @ {:#x}" ), target );
			}
			else
			{
				logging::console::print( xs( "[glove tint] FALHA ao criar hook @ {:#x}" ), target );
			}
		}
		else
		{
			logging::console::print( xs( "[glove tint] pattern msys_material_variable_resolve NAO encontrada" ) );
		}
	}

	// ⚠️ LICAO DE 2026-08-05: NAO hookar a funcao de append nem a entrada das
	// funcoes de composite — as duas tentativas derrubaram TODAS as skins. O append
	// e so CHAMADO, e os hooks sao MIDHOOKS ancorados no meio da funcao, sem tocar
	// no prologo (mesma razao pela qual o amphs usa safetyhook::create_mid).
	void paintkit_colors::bump_build_generation( std::uint16_t def )
	{
		++this->m_build_generation[ def % k_generation_slots ];
	}

	std::uint32_t paintkit_colors::build_generation( std::uint16_t def ) const
	{
		return this->m_build_generation[ def % k_generation_slots ];
	}

	void paintkit_colors::inject_at( void* vec, std::uintptr_t item_view, bool allow_glove_fallback )
	{
		if ( !vec )
		{
			return;
		}

		const settings::changer::applied_skin* skin{ nullptr };
		settings::changer::applied_skin preview_skin{};
		bool is_preview_item = false;
		bool is_inventory_item = false;
		bool is_local_item = false;
        bool is_sync_item = false;
		if (item_view) {
			const auto id = memory::safe_read<std::uint64_t>(item_view + SCHEMA("C_EconItemView", "m_iItemID"_hash));
			const auto account = memory::safe_read<std::uint32_t>(item_view + SCHEMA("C_EconItemView", "m_iAccountID"_hash)).value_or(0);
            const auto def = memory::safe_read<std::uint16_t>(item_view + SCHEMA("C_EconItemView", "m_iItemDefinitionIndex"_hash)).value_or(0);
            is_sync_item = id && synchronization::is_item(*id);
            const bool sync_palette = is_sync_item && synchronization::skin(account,def,preview_skin);
            if (sync_palette && preview_skin.custom_colors) skin = &preview_skin;
            is_preview_item = !is_sync_item && id && preview::item::color_override(*id, preview_skin);
			is_inventory_item = id && *id != 0xf000000000000010ull && !is_preview_item;
			if (is_preview_item && preview_skin.custom_colors) skin = &preview_skin;
			is_local_item = !is_sync_item && !is_preview_item && id && equipment::local_skin(*id, preview_skin);
			if (is_local_item && preview_skin.custom_colors)
				skin = &preview_skin;
		}

		if ( item_view && !is_sync_item && !is_preview_item && !is_inventory_item )
		{
			if ( const auto def = memory::safe_read<std::uint16_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) ) )
			{
				skin = skin_for_def( *def );
			}
		}

		// A material build belongs to its item view, not to the currently held
		// weapon. In particular, a valid item with custom colors disabled must
		// not inherit the previous knife's tint during a weapon switch.

		if ( !skin && !is_sync_item && !is_preview_item && !is_inventory_item && allow_glove_fallback )
		{
			skin = selected_glove_skin( );
		}

		std::uint16_t build_def{};
		std::uint64_t build_id{};
		if ( item_view )
		{
			build_def = memory::safe_read<std::uint16_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) ).value_or( 0 );
			build_id = memory::safe_read<std::uint64_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemID"_hash ) ).value_or( 0 );
		}

		auto glove_names = allow_glove_fallback;
		auto knife_build = false;
		if ( build_def )
		{
			if ( const auto item = g_econ_item_system.find_def( static_cast< std::int16_t >( build_def ) ) )
			{
				glove_names = item->category == econ_item_system::item_category::glove;
				knife_build = item->category == econ_item_system::item_category::knife;
			}
		}

		// ⚠️ Cache do CCompositeMaterialManager (RE client 2026-10-03): a chave e o
		// hash de uma STRING do descritor (sub_1814CB160: vcompmat + nome
		// "workshop preview weapon" + resolucao + valores das loose vars) — o
		// MODELO da arma nao entra. Na conclusao do job (sub_1814D97A0), job que
		// saiu VAZIO (modelo/inputs ainda carregando logo apos o SetModel da troca
		// de faca) recebe o material em cache da mesma chave. Duas facas com o mesmo
		// kit/seed/wear (ex.: Shadow Daggers CH -> Bayonet CH, ou o preview 3d de
		// outra faca com o mesmo kit) tem a MESMA chave: a faca nova ganhava o
		// composite montado com o composite_inputs (AO/mascaras/UV) do OUTRO
		// modelo, ficava com cara de aco liso, contava como material vivo
		// (material lost nunca disparava) e o HUD copiava o mesmo material.
		// Uma loose var COLOR4 com o def index (serializada como "r, g, b, a" na
		// chave, sub_1814E3FF0 tipo 9) separa o cache por modelo de faca. O
		// shader nao le essa var; e o mesmo truque do amphs_pattern_key.
		// 10-24: vale pra TODA arma (faca, arma, C4), nao so faca. Kits genericos
		// (Case Hardened 44, Crimson Web 12, Fade 38, Urban Masked, Forest DDPAT...)
		// sao compartilhados entre modelos: AK Case Hardened seed 0 wear 0.01 e a
		// faca/preview Case Hardened com os mesmos valores colidiam na mesma chave
		// e uma delas recebia o composite montado com as mascaras do OUTRO modelo
		// (aco liso / cinza, contando como material vivo — nenhum vigia pega).
		// 10-24 (log do usuario + RE do CCompositeMaterialManager): o preview 3D do
		// menu monta Deagle/AWP com o MESMO def/kit/seed/wear da arma na mao ->
		// mesma chave -> a arma recebia o composite do preview (e vice-versa), e o
		// job do nosso rebuild nem montava (cache hit no estado 0). Preview ganha
		// bit proprio (0x00800000) e cada rebuild explicito do changer sobe a
		// geracao do def (bits 16..22): composite sempre montado do zero pra arma.
		if ( build_def && !glove_names )
		{
			auto key = 0x4B000000u | static_cast< std::uint32_t >( build_def );
			if ( is_preview_item ) key |= 0x00800000u;
			else key |= ( this->build_generation( build_def ) & 0x7Fu ) << 16;
			if ( !append_color4( vec, "amphs_model_key", key ) )
			{
				return;
			}

			if ( log_changed( 0x4B4E494645000000ull ^ build_def ^ ( is_preview_item ? 0x100000000ull : 0ull ), key ) )
			{
				logging::console::print( xs( "[pk colors] {} composite key def={} item={:#x} key={:#x} preview={}" ),
					knife_build ? "knife" : "weapon", build_def, build_id, key, is_preview_item );
			}
		}

        if (glove_names) {
            if (skin && item_view) {
                publish_glove(item_view,*skin);
                // A small wear key reaches the native item, but color-only
                // builds can still reuse the previous glove composite. Carry
                // the exact palette in the composite's loose-variable inputs
                // so cache identity changes with the edit. The glove template
                // continues to consume wear; the resolver applies these colors
                // to the shader channels during texture generation.
                static constexpr const char* palette_keys[8]{
                    "amphs_glove_color_0", "amphs_glove_color_1", "amphs_glove_color_2", "amphs_glove_color_3",
                    "amphs_glove_color_4", "amphs_glove_color_5", "amphs_glove_color_6", "amphs_glove_color_7"};
                for (int i=0;i<8;++i)
                    if (!append_color4(vec,palette_keys[i],skin->colors[i])) return;
                const auto l=layout_for(static_cast<std::int16_t>(build_def),skin->paint_kit_id);
                std::uint64_t sig=0xcbf29ce484222325ull;
                for (const auto c:skin->colors) sig=(sig^c)*0x100000001B3ull;
                if (log_changed((static_cast<std::uint64_t>(build_def)<<32)^static_cast<std::uint32_t>(skin->paint_kit_id),sig))
                    logging::console::print(xs("[pk colors] build glove def={} kit={} pickers={} -> {}"),
                        build_def,skin->paint_kit_id,l.count,l.mechanism ? l.mechanism : "?");
            }
            return;
        }

		// Desenho do usuario (skin_paint) sem o Colors ligado: entra o pattern com as
		// cores ORIGINAIS + o desenho. Item de outro usuario (sync) nunca leva.
		settings::changer::applied_skin paint_only{};
		if ( !skin && build_def && !is_sync_item )
		{
			const settings::changer::applied_skin* base{ nullptr };
			if ( is_preview_item || is_local_item ) base = &preview_skin;
			else if ( !is_inventory_item ) base = any_skin_for_def( static_cast< std::int16_t >( build_def ) );

			if ( base && base->paint_kit_id > 0 && skin_paint::revision( static_cast< std::int16_t >( build_def ), base->paint_kit_id ) )
			{
				paint_only = *base;
				paint_only.custom_colors = true;
				std::fill( std::begin( paint_only.colors ), std::end( paint_only.colors ), k_unset );
				skin = &paint_only;
			}
		}

		if ( !skin )
		{
			return;
		}

		const auto l = layout_for( static_cast< std::int16_t >( build_def ), skin->paint_kit_id );

		// ── slots g_vColor0..3 ──────────────────────────────────────────────
		// loose var: kits legacy (econ_instance e o ultimo a escrever). Valor
		// k_unset = cor original do kit, nao sobrescreve.
		struct { std::array<std::uint32_t, 4> color{}; std::uint8_t mask{}; } slots{};
		for ( auto i = 0; i < l.count; ++i )
		{
			if ( l.kind[ i ] != picker_kind::slot || skin->colors[ i ] == k_unset )
			{
				continue;
			}

			const auto slot = l.index[ i ];
			if ( !append_color4( vec, k_weapon_names[ slot ], skin->colors[ i ] ) )
			{
				return;
			}

			slots.color[ slot ] = skin->colors[ i ];
			slots.mask |= static_cast< std::uint8_t >( 1u << slot );
		}

		// kits standalone: o hook do executor de mutators re-aplica o
		// econ_instance depois do exposed_params (ver on_mutator_execute)
		if ( slots.mask && l.standalone )
		{
			g_standalone_override_used.store( true, std::memory_order_relaxed );
		}

		// ── pattern ─────────────────────────────────────────────────────────
		const char* pattern_state = "none";
		std::string texture{};
		// Desenho do usuario por cima do pattern (skin_paint): entra no MESMO vtex do
		// recolor, entao muda a identidade da textura junto com a revisao dele. Item
		// de outro usuario (sync) nunca leva o desenho local.
		const auto paint_rev = ( l.pattern && build_def && !is_sync_item )
			? skin_paint::revision( static_cast< std::int16_t >( build_def ), skin->paint_kit_id ) : 0u;
		if ( l.pattern )
		{
			const paint_ref paint{ static_cast< std::int16_t >( build_def ), skin->paint_kit_id, paint_rev };

			std::vector<std::uint32_t> targets;
			auto changed = false;
			for ( auto i = 0; i < l.count; ++i )
			{
				if ( l.kind[ i ] != picker_kind::pattern )
				{
					continue;
				}

				const auto value = skin->colors[ i ] == k_unset ? l.defaults[ i ] : skin->colors[ i ];
				changed |= ( value & 0xFFFFFF ) != ( l.defaults[ i ] & 0xFFFFFF );
				targets.push_back( value );
			}

			if ( l.pending )
			{
				pattern_state = "palette pending";
				std::lock_guard lock{ g_pattern_mutex };
				g_patterns[ std::string{ l.pattern } ].build_waiting = true;
			}
			else if ( !changed && !paint.rev )
			{
				pattern_state = "unchanged";
			}
			else
			{
				const std::string resource{ l.pattern };
				auto hash = recolor::palette_hash( targets, std::hash<std::string>{ }( resource ) );
				if ( paint.rev )
				{
					hash = ( hash ^ ( ( static_cast< std::uint64_t >( paint.rev ) << 20 ) | build_def ) ) * 0x100000001B3ull;
					if ( !hash ) hash = 1;
				}
				{
					std::lock_guard lock{ g_pattern_mutex };
					auto& info = g_patterns[ resource ];
					if ( const auto it = info.textures.find( hash ); it != info.textures.end( ) )
					{
						texture = it->second;
						pattern_state = "ready";
					}
					else
					{
						// enquanto a nova nao fica pronta, a ultima gerada (drag de cor)
						texture = info.last_ready;
						pattern_state = texture.empty( ) ? "generating" : "generating (previous)";
					}
				}

				if ( std::strcmp( pattern_state, "ready" ) != 0 )
				{
					request_texture( resource, targets, hash, paint, changed );
				}
			}

			if ( !texture.empty( ) && !append_texture( vec, "g_tPattern", texture.c_str( ) ) )
			{
				pattern_state = "append FAILED (resource_name_set)";
			}
			else if ( !texture.empty( ) )
			{
				// Kit standalone: o exposed_params do kit traz o g_tPattern ORIGINAL e
				// e copiado depois do econ_instance — sem o re-merge o nosso pattern
				// (recolor e/ou desenho do skin_paint) era trocado de volta. Antes isto
				// so ligava com cor de slot mudada (o ramo de baixo era inalcancavel):
				// desenho/recolor de pattern puro sumia em toda AWP/arma standalone.
				if ( l.standalone )
				{
					g_standalone_override_used.store( true, std::memory_order_relaxed );
				}

				// O cache do composite identifica o material pelos VALORES das
				// loose vars, nao pelo nome do recurso: com so o g_tPattern
				// mudando (kit de pattern puro, ex. Asiimov) o 2o custom reusava
				// o composite do 1o — preview e arma ficavam na cor antiga. Mesmo
				// truque das luvas: a identidade da textura vai como COLOR4.
				const auto key = std::hash<std::string>{ }( texture );
				if ( !append_color4( vec, "amphs_pattern_key_0", static_cast< std::uint32_t >( key ) )
					|| !append_color4( vec, "amphs_pattern_key_1", static_cast< std::uint32_t >( key >> 32 ) ) )
				{
					return;
				}
			}
		}

		if ( slots.mask || !texture.empty( ) )
		{
			g_kv_diag_budget.store( 4, std::memory_order_relaxed );
		}

		std::uint64_t sig = 0xcbf29ce484222325ull ^ static_cast< std::uint64_t >( l.count );
		for ( const auto c : skin->colors )
		{
			sig = ( sig ^ c ) * 0x100000001B3ull;
		}

		sig ^= std::hash<std::string>{ }( texture ) + static_cast< std::uint64_t >( l.pending );
		sig ^= static_cast< std::uint64_t >( paint_rev ) << 17;
		if ( log_changed( ( static_cast< std::uint64_t >( build_def ) << 32 ) ^ static_cast< std::uint32_t >( skin->paint_kit_id ) ^ ( build_id << 1 ), sig ) )
		{
			logging::console::print( xs( "[pk colors] build def={} kit={} item={:#x} pickers={} slots_mask={:#x}{} pattern={} paint={:#x} tex={} -> {}" ),
				build_def, skin->paint_kit_id, build_id, l.count, slots.mask,
				l.standalone ? " standalone(econ re-apply)" : "",
				pattern_state, paint_rev, texture.empty( ) ? std::string( "-" ) : texture, l.mechanism ? l.mechanism : "?" );
		}
	}

} // namespace features::changer
