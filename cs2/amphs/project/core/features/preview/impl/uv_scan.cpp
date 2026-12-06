#include <pch/pch.hpp>
#include <core/features/preview/uv_scan.hpp>
#include <core/features/preview/preview.hpp>
#include <core/features/changer/sticker_image_vtex.hpp>
#include <core/features/features.hpp>
#include <core/systems/systems.hpp>
#include <protection/game_addresses.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/game_path.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/threadpool/threadpool.hpp>

namespace features::preview::uv_scan {

	namespace {
		using image = changer::recolor::image;

		constexpr int k_patterns{ 2 + k_bits * 2 }; // branco, preto, bits de u, bits de v
		constexpr int k_texture{ 1024 };
		constexpr int k_cells{ 1 << k_bits };
		constexpr const char* k_dir{ "materials/amphs_scan" };
		constexpr int k_version{ 1 };               // entra no nome: conteudo novo = arquivo novo

		// espera (em frames de render) entre pedir um padrao e ler a imagem
		constexpr int k_first_wait{ 6 };
		constexpr int k_step_wait{ 3 };
		constexpr int k_retry_wait{ 2 };
		constexpr int k_min_contrast{ 40 };          // branco - preto minimo pra contar como arma
		constexpr float k_bit_margin{ 0.20f };       // |t - 0.5| abaixo disso = bit ilegivel (listra virou cinza)
		constexpr int k_min_bits{ 5 };               // menos que isso por eixo = pixel descartado

		// ── menu -> jogo ────────────────────────────────────────────────────
		std::atomic_bool g_wanted{ false };
		std::atomic_int g_pattern{ -1 };

		// ── texturas (worker) e materiais (thread do jogo) ──────────────────
		std::atomic_int g_textures{ 0 };             // 0 nada, 1 gerando, 2 prontas, 3 falhou
		std::atomic_bool g_materials_ready{ false };
		std::atomic<std::uintptr_t> g_materials[ k_patterns ]{};
		std::atomic<const char*> g_setup_error{ "" };

		[[nodiscard]] std::string texture_name( int pattern )
		{
			char name[ 64 ]{};
			std::snprintf( name, sizeof( name ), "%s/scan%d_%02d", k_dir, k_version, pattern );
			return name;
		}

		[[nodiscard]] std::vector<std::uint8_t> as_bytes( const std::vector<std::byte>& raw )
		{
			std::vector<std::uint8_t> out( raw.size( ) );
			if ( !raw.empty( ) ) std::memcpy( out.data( ), raw.data( ), raw.size( ) );
			return out;
		}

		// Padrao k num RGBA 1024². R = G = o bit (0/255), B = paridade de k (0/255
		// constante): duas cores por bloco, que o BC7 modo 6 guarda sem erro.
		void fill_pattern( image& img, int pattern )
		{
			const auto parity = static_cast< std::uint8_t >( pattern % 2 == 0 ? 255 : 0 );
			const auto bit_index = pattern >= 2 ? ( pattern - 2 ) % k_bits : 0; // 0 = bit mais alto
			const auto vertical = pattern >= 2 + k_bits;

			for ( auto y = 0; y < k_texture; ++y )
			{
				auto* row = img.rgba.data( ) + static_cast< std::size_t >( y ) * k_texture * 4;
				for ( auto x = 0; x < k_texture; ++x )
				{
					std::uint8_t value{};
					if ( pattern == 0 ) value = 255;
					else if ( pattern >= 2 )
					{
						const auto cell = ( vertical ? y : x ) * k_cells / k_texture;
						const auto gray = cell ^ ( cell >> 1 );
						value = ( ( gray >> ( k_bits - 1 - bit_index ) ) & 1 ) ? 255 : 0;
					}

					row[ x * 4 ] = value;
					row[ x * 4 + 1 ] = value;
					row[ x * 4 + 2 ] = parity;
					row[ x * 4 + 3 ] = 255;
				}
			}
		}

		// Um vtex BC7 1024² do proprio jogo pra servir de molde (header/mips): o
		// mesmo tipo de adesivo de 2014 que o sticker_images usa de portador.
		[[nodiscard]] std::vector<std::uint8_t> find_mold( )
		{
			namespace vtex = changer::sticker_images::vtex;
			image probe{ k_texture, k_texture, std::vector<std::uint8_t>( static_cast< std::size_t >( k_texture ) * k_texture * 4, 255 ) };

			auto tried{ 0 };
			for ( const auto& kit : changer::g_econ_item_system.sticker_kits( ) )
			{
				if ( !kit.material.starts_with( "dreamhack/" ) && !kit.material.starts_with( "standard/" ) && !kit.material.starts_with( "stickers2/" ) ) continue;
				if ( ++tried > 40 ) break;

				const auto vmat = as_bytes( changer::g_econ_item_system.read_game_file( "stickers/" + kit.material + ".vmat" ) );
				const auto textures = vtex::external_textures( vmat, "stickers/" );
				if ( textures.size( ) != 1 || textures.front( ).size( ) <= 5 ) continue;

				auto original = as_bytes( changer::g_econ_item_system.read_game_file( textures.front( ).substr( 0, textures.front( ).size( ) - 5 ) ) );
				if ( original.empty( ) || vtex::build( original, probe ).empty( ) ) continue;
				return original;
			}
			return {};
		}

		void generate_textures( )
		{
			threadpool::run( [ ]( )
				{
					namespace vtex = changer::sticker_images::vtex;
					const auto started = std::chrono::steady_clock::now( );
					const auto game = game_path::csgo_directory( );
					const auto mold = find_mold( );
					if ( !game || mold.empty( ) )
					{
						g_setup_error.store( "No base texture found for the 3D reader.", std::memory_order_release );
						g_textures.store( 3, std::memory_order_release );
						logging::console::print( xs( "[uv scan] sem molde de textura (game={} mold={})" ), game.has_value( ), mold.size( ) );
						return;
					}

					std::error_code error;
					std::filesystem::create_directories( *game / k_dir, error );

					image img{ k_texture, k_texture, std::vector<std::uint8_t>( static_cast< std::size_t >( k_texture ) * k_texture * 4 ) };
					for ( auto pattern = 0; pattern < k_patterns; ++pattern )
					{
						fill_pattern( img, pattern );
						const auto out = vtex::build( mold, img );

						std::ofstream stream( *game / ( texture_name( pattern ) + ".vtex_c" ), std::ios::binary | std::ios::trunc );
						stream.write( reinterpret_cast< const char* >( out.data( ) ), static_cast< std::streamsize >( out.size( ) ) );
						stream.close( );
						if ( out.empty( ) || stream.fail( ) )
						{
							g_setup_error.store( "Could not write the 3D reader textures.", std::memory_order_release );
							g_textures.store( 3, std::memory_order_release );
							logging::console::print( xs( "[uv scan] falha ao gravar o padrao {} (bytes={})" ), pattern, out.size( ) );
							return;
						}
					}

					const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now( ) - started ).count( );
					logging::console::print( xs( "[uv scan] {} texturas de leitura gravadas em {} ms" ), k_patterns, ms );
					g_textures.store( 2, std::memory_order_release );
				}, threadpool::job_priority::low );
		}

		// mesmo buffer/fluxo do precache dos outros vtex soltos (paintkit_colors, materials)
		struct resource_buffer
		{
			std::uint32_t length{};
			std::uint32_t flags{ 0xc00000c8 };
			union { std::uintptr_t ptr; std::uint8_t data[ 0xc8 ]; };
			std::uintptr_t unknown{};
			std::uintptr_t type{};
		};

		[[nodiscard]] bool create_materials( )
		{
			const auto init_path = PATTERN( patterns::init_particle_path_buffer );
			const auto precache = PATTERN( patterns::resource_system_precache );
			if ( !init_path || !precache || !addresses::globals::resource_system ) return false;

			for ( auto pattern = 0; pattern < k_patterns; ++pattern )
			{
				const auto texture = texture_name( pattern ) + ".vtex";
				resource_buffer buffer{};
				memory::call<void>( init_path, &buffer, texture.c_str( ) );
				buffer.type = 'xetv';
				memory::call<void>( precache, addresses::globals::resource_system, &buffer, "" );
			}

			for ( auto pattern = 0; pattern < k_patterns; ++pattern )
			{
				// Sem luz, opaco, com profundidade: a cor que sai e a da textura no UV da
				// malha. Sem F_PAINT_VERTEX_COLORS: o COLOR0 da arma nao e branco.
				char kv[ 768 ]{};
				std::snprintf( kv, sizeof( kv ),
					"<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}\n"
					"format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n"
					"{\n"
					"\tshader = \"csgo_unlitgeneric.vfx\"\n"
					"\tF_RENDER_BACKFACES = 0\n"
					"\tF_PAINT_VERTEX_COLORS = 0\n"
					"\tg_vColorTint = [1.0, 1.0, 1.0, 1.0]\n"
					"\tg_tColor = resource:\"%s.vtex\"\n"
					"\tg_tNormal = resource:\"materials/default/default_normal_tga_7652cb.vtex\"\n"
					"}\n", texture_name( pattern ).c_str( ) );

				char name[ 64 ]{};
				std::snprintf( name, sizeof( name ), "materials/dev/amphs_scan%d_%02d.vmat", k_version, pattern );
				const auto material = systems::materials::load( kv, name );
				if ( !material )
				{
					logging::console::print( xs( "[uv scan] material do padrao {} nao foi criado" ), pattern );
					return false;
				}
				g_materials[ pattern ].store( material, std::memory_order_release );
			}
			return true;
		}

		// ── leitura (so a thread de render) ─────────────────────────────────
		struct reader
		{
			state st{ state::off };
			std::uint64_t key{};
			int step{ -1 };
			int wait{};
			int attempts{};
			std::chrono::steady_clock::time_point started{};
			const char* error{ "" };

			std::uint32_t w{}, h{};
			std::vector<std::uint8_t> frame{};
			std::vector<std::uint8_t> before_r{}; // a arma com a skin, antes de qualquer padrao
			std::vector<std::uint8_t> white_r{}, white_b{}, black_r{}, black_b{};
			std::vector<std::uint16_t> gray[ 2 ]{};
			std::vector<std::uint8_t> bits[ 2 ]{}; // bits confiaveis; 0x80 = parou (bit ilegivel)

			std::vector<std::uint16_t> map_u{}, map_v{};
			int map_w{}, map_h{};
		};

		reader g{};

		void request_pattern( int pattern, int wait )
		{
			g.step = pattern;
			g.wait = wait;
			g_pattern.store( pattern, std::memory_order_release );
		}

		void copy_channel( std::vector<std::uint8_t>& out, int channel );

		void start( std::uint64_t key )
		{
			g.key = key;
			g.attempts = 0;
			g.error = "";
			g.started = std::chrono::steady_clock::now( );
			g.st = state::scanning;

			// Como a arma esta AGORA (skin normal): o branco so vale quando a imagem
			// mudar em relacao a isto — a troca de material leva alguns frames.
			std::uint32_t w{}, h{};
			g.before_r.clear( );
			if ( preview::read_frame_pixels( g.frame, w, h ) )
			{
				g.w = w;
				g.h = h;
				copy_channel( g.before_r, 0 );
			}

			request_pattern( 0, k_first_wait );
		}

		void fail( const char* why )
		{
			g.st = state::failed;
			g.error = why;
			g.step = -1;
			g_pattern.store( -1, std::memory_order_release );
			logging::console::print( xs( "[uv scan] falhou: {} (frame {}x{})" ), why, g.w, g.h );
		}

		void copy_channel( std::vector<std::uint8_t>& out, int channel )
		{
			const auto count = static_cast< std::size_t >( g.w ) * g.h;
			out.resize( count );
			for ( std::size_t i = 0; i < count; ++i ) out[ i ] = g.frame[ i * 4 + channel ];
		}

		// O frame lido ja e o do padrao pedido? Confere pelo azul (paridade).
		[[nodiscard]] bool parity_matches( int pattern )
		{
			const auto expect_high = pattern % 2 == 0;
			const auto count = static_cast< std::size_t >( g.w ) * g.h;
			std::size_t total{}, matched{};
			for ( std::size_t i = 0; i < count; i += 7 )
			{
				const auto range = static_cast< int >( g.white_b[ i ] ) - static_cast< int >( g.black_b[ i ] );
				if ( range < k_min_contrast ) continue;
				++total;
				const auto high = ( static_cast< int >( g.frame[ i * 4 + 2 ] ) - static_cast< int >( g.black_b[ i ] ) ) * 2 > range;
				matched += high == expect_high;
			}
			// azul sem contraste (shader/cena diferente): sem como conferir, vale a espera fixa
			return total < 200 || matched * 100 >= total * 85;
		}

		void accumulate( int pattern )
		{
			const auto axis = ( pattern - 2 ) / k_bits;
			const auto bit = ( pattern - 2 ) % k_bits;
			auto& gray = g.gray[ axis ];
			auto& bits = g.bits[ axis ];
			const auto count = static_cast< std::size_t >( g.w ) * g.h;
			for ( std::size_t i = 0; i < count; ++i )
			{
				if ( bits[ i ] != bit ) continue; // parou antes ou fora da arma (0xFF)
				const auto range = static_cast< float >( static_cast< int >( g.white_r[ i ] ) - static_cast< int >( g.black_r[ i ] ) );
				const auto t = ( static_cast< float >( g.frame[ i * 4 ] ) - static_cast< float >( g.black_r[ i ] ) ) / range;
				if ( std::fabs( t - 0.5f ) < k_bit_margin )
				{
					bits[ i ] |= 0x80;
					continue;
				}
				if ( t > 0.5f ) gray[ i ] = static_cast< std::uint16_t >( gray[ i ] | ( 1u << ( k_bits - 1 - bit ) ) );
				bits[ i ] = static_cast< std::uint8_t >( bit + 1 );
			}
		}

		// n bits de cima do codigo de Gray -> centro da celula, em 0..65534
		[[nodiscard]] std::uint16_t decode( std::uint16_t gray, int n )
		{
			auto prefix = static_cast< std::uint32_t >( gray ) >> ( k_bits - n );
			std::uint32_t binary{};
			for ( ; prefix; prefix >>= 1 ) binary ^= prefix;
			const auto cell = static_cast< float >( 1u << ( k_bits - n ) );
			const auto value = ( static_cast< float >( binary ) + 0.5f ) * cell / static_cast< float >( k_cells );
			return static_cast< std::uint16_t >( std::clamp( value, 0.0f, 1.0f ) * 65534.0f );
		}

		// O que sai da leitura e o CENTRO da celula que cada pixel resolveu (degraus).
		// A textura varia suave na tela, entao a media dos vizinhos devolve a rampa
		// de verdade (precisao abaixo da celula) e deixa a diferenca entre vizinhos
		// usavel como escala local pelo pincel. Vizinho longe demais em valor = outro
		// pedaco do UV (costura): fica fora da media.
		// guide = o outro eixo: costura em qualquer um dos dois tira o vizinho da media.
		void smooth( std::vector<std::uint16_t>& map, const std::vector<std::uint16_t>& guide, int w, int h )
		{
			constexpr int k_radius{ 3 };
			constexpr int k_seam{ 1536 }; // ~24 texels de 1024
			std::vector<std::uint16_t> temp( map.size( ) );

			for ( auto pass = 0; pass < 2; ++pass )
			{
				for ( auto axis = 0; axis < 2; ++axis )
				{
					const auto stride = axis == 0 ? 1 : w;
					const auto length = axis == 0 ? w : h;
					for ( auto y = 0; y < h; ++y )
					{
						for ( auto x = 0; x < w; ++x )
						{
							const auto i = static_cast< std::size_t >( y ) * w + x;
							const auto center = map[ i ];
							if ( center == k_none ) { temp[ i ] = k_none; continue; }

							const auto position = axis == 0 ? x : y;
							std::uint32_t sum{}, taps{};
							for ( auto k = -k_radius; k <= k_radius; ++k )
							{
								if ( position + k < 0 || position + k >= length ) continue;
								const auto j = static_cast< std::size_t >( static_cast< std::ptrdiff_t >( i ) + static_cast< std::ptrdiff_t >( k ) * stride );
								const auto value = map[ j ];
								if ( value == k_none || std::abs( static_cast< int >( value ) - static_cast< int >( center ) ) > k_seam
									|| std::abs( static_cast< int >( guide[ j ] ) - static_cast< int >( guide[ i ] ) ) > k_seam ) continue;
								sum += value;
								++taps;
							}
							temp[ i ] = static_cast< std::uint16_t >( sum / taps ); // o proprio centro sempre entra
						}
					}
					map.swap( temp );
				}
			}
		}

		void finish( )
		{
			const auto count = static_cast< std::size_t >( g.w ) * g.h;
			g.map_u.assign( count, k_none );
			g.map_v.assign( count, k_none );

			std::size_t valid{};
			std::uint64_t bit_sum{};
			for ( std::size_t i = 0; i < count; ++i )
			{
				const auto nu = g.bits[ 0 ][ i ] == 0xFF ? 0 : g.bits[ 0 ][ i ] & 0x7F;
				const auto nv = g.bits[ 1 ][ i ] == 0xFF ? 0 : g.bits[ 1 ][ i ] & 0x7F;
				if ( nu < k_min_bits || nv < k_min_bits ) continue;
				g.map_u[ i ] = decode( g.gray[ 0 ][ i ], nu );
				g.map_v[ i ] = decode( g.gray[ 1 ][ i ], nv );
				++valid;
				bit_sum += static_cast< std::uint64_t >( nu + nv );
			}

			smooth( g.map_u, g.map_v, static_cast< int >( g.w ), static_cast< int >( g.h ) );
			smooth( g.map_v, g.map_u, static_cast< int >( g.w ), static_cast< int >( g.h ) );

			g.map_w = static_cast< int >( g.w );
			g.map_h = static_cast< int >( g.h );
			g.step = -1;
			g_pattern.store( -1, std::memory_order_release );

			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now( ) - g.started ).count( );
			logging::console::print( xs( "[uv scan] pronto: frame {}x{} pixels na arma={} bits medios={:.1f}/{} em {} ms" ),
				g.w, g.h, valid, valid ? static_cast< double >( bit_sum ) / static_cast< double >( valid ) * 0.5 : 0.0, k_bits, ms );

			// os buffers da leitura so servem durante ela
			for ( auto* buffer : { &g.frame, &g.before_r, &g.white_r, &g.white_b, &g.black_r, &g.black_b, &g.bits[ 0 ], &g.bits[ 1 ] } ) std::vector<std::uint8_t>{}.swap( *buffer );
			for ( auto& gray : g.gray ) std::vector<std::uint16_t>{}.swap( gray );

			if ( valid < 400 ) fail( "The weapon surface could not be read." );
			else g.st = state::ready;
		}

		void step( )
		{
			std::uint32_t w{}, h{};
			if ( !preview::read_frame_pixels( g.frame, w, h ) )
			{
				g.wait = k_retry_wait;
				if ( ++g.attempts > 60 ) fail( "The 3D preview image is not available." );
				return;
			}

			if ( g.step == 0 )
			{
				// o branco chegou quando a imagem deixou de ser a da skin (ate 12 tentativas:
				// skin quase branca nao muda, e ai vale a espera)
				if ( w == g.w && h == g.h && g.before_r.size( ) == static_cast< std::size_t >( w ) * h && g.attempts < 12 )
				{
					std::size_t changed{};
					for ( std::size_t i = 0; i < g.before_r.size( ); i += 5 )
						changed += std::abs( static_cast< int >( g.frame[ i * 4 ] ) - static_cast< int >( g.before_r[ i ] ) ) >= 30;
					if ( changed < 150 )
					{
						g.wait = k_retry_wait;
						++g.attempts;
						return;
					}
				}

				g.w = w;
				g.h = h;
				copy_channel( g.white_r, 0 );
				copy_channel( g.white_b, 2 );
				g.attempts = 0;
				request_pattern( 1, k_step_wait );
				return;
			}

			if ( w != g.w || h != g.h )
			{
				// o painel foi remontado noutro tamanho no meio: recomeca
				start( g.key );
				return;
			}

			const auto count = static_cast< std::size_t >( w ) * h;
			if ( g.step == 1 )
			{
				// o preto chegou quando muita coisa que era clara escureceu
				std::size_t dark{};
				for ( std::size_t i = 0; i < count; i += 5 )
					dark += static_cast< int >( g.white_r[ i ] ) - static_cast< int >( g.frame[ i * 4 ] ) >= k_min_contrast;
				if ( dark < 120 )
				{
					g.wait = k_retry_wait;
					if ( ++g.attempts > 40 ) fail( "The weapon did not switch to the reader material." );
					return;
				}

				copy_channel( g.black_r, 0 );
				copy_channel( g.black_b, 2 );
				for ( auto axis = 0; axis < 2; ++axis )
				{
					g.gray[ axis ].assign( count, 0 );
					g.bits[ axis ].assign( count, 0xFF );
				}
				for ( std::size_t i = 0; i < count; ++i )
				{
					if ( static_cast< int >( g.white_r[ i ] ) - static_cast< int >( g.black_r[ i ] ) >= k_min_contrast ) g.bits[ 0 ][ i ] = g.bits[ 1 ][ i ] = 0;
				}
				g.attempts = 0;
				request_pattern( 2, k_step_wait );
				return;
			}

			if ( !parity_matches( g.step ) )
			{
				g.wait = k_retry_wait;
				if ( ++g.attempts > 40 ) fail( "The reader patterns did not arrive in order." );
				return;
			}

			accumulate( g.step );
			g.attempts = 0;
			if ( g.step + 1 < k_patterns ) request_pattern( g.step + 1, k_step_wait );
			else finish( );
		}
	} // namespace

	void tick( bool wanted, std::uint64_t view_key )
	{
		g_wanted.store( wanted, std::memory_order_release );
		if ( !wanted )
		{
			g_pattern.store( -1, std::memory_order_release );
			g = {};
			return;
		}

		if ( g_textures.load( std::memory_order_acquire ) == 3 )
		{
			g.st = state::failed;
			g.error = g_setup_error.load( std::memory_order_acquire );
			return;
		}

		if ( !g_materials_ready.load( std::memory_order_acquire ) )
		{
			// ainda gerando, ou o mapa trocou e os materiais morreram
			g_pattern.store( -1, std::memory_order_release );
			g.step = -1;
			if ( g.st != state::ready ) g.st = state::preparing;
			return;
		}

		if ( !view_key )
		{
			// ainda sem imagem do preview: so deixa os materiais prontos
			if ( g.step >= 0 )
			{
				g.step = -1;
				g_pattern.store( -1, std::memory_order_release );
			}
			if ( g.st != state::ready ) g.st = state::preparing;
			return;
		}

		if ( g.step < 0 )
		{
			if ( ( g.st == state::ready || g.st == state::failed ) && g.key == view_key ) return;
			start( view_key );
			return;
		}

		if ( g.key != view_key )
		{
			start( view_key );
			return;
		}

		if ( std::chrono::steady_clock::now( ) - g.started > std::chrono::seconds( 8 ) )
		{
			fail( "Reading the weapon surface took too long." );
			return;
		}

		if ( --g.wait > 0 ) return;
		step( );
	}

	state current( ) { return g.st; }

	float progress( )
	{
		return g.st == state::scanning && g.step >= 0 ? static_cast< float >( g.step ) / static_cast< float >( k_patterns ) : g.st == state::ready ? 1.0f : 0.0f;
	}

	const char* error( ) { return g.error ? g.error : ""; }

	bool get( surface& out )
	{
		if ( g.st != state::ready || g.map_w <= 0 || g.map_h <= 0 ) return false;
		out = { g.map_w, g.map_h, g.map_u.data( ), g.map_v.data( ) };
		return true;
	}

	void on_game_frame( )
	{
		if ( !g_wanted.load( std::memory_order_acquire ) ) return;

		const auto textures = g_textures.load( std::memory_order_acquire );
		if ( textures == 0 )
		{
			if ( changer::g_econ_item_system.sticker_kits( ).empty( ) ) return; // items_game ainda nao parseado
			g_textures.store( 1, std::memory_order_release );
			generate_textures( );
			return;
		}

		if ( textures != 2 || g_materials_ready.load( std::memory_order_acquire ) ) return;

		if ( create_materials( ) )
		{
			g_materials_ready.store( true, std::memory_order_release );
			logging::console::print( xs( "[uv scan] {} materiais de leitura criados" ), k_patterns );
		}
		else
		{
			g_setup_error.store( "Could not create the 3D reader materials.", std::memory_order_release );
			g_textures.store( 3, std::memory_order_release );
		}
	}

	void level_shutdown( )
	{
		g_pattern.store( -1, std::memory_order_release );
		g_materials_ready.store( false, std::memory_order_release );
		for ( auto& material : g_materials ) material.store( 0, std::memory_order_release );
		// falha de criacao de material pode ter sido do mapa que saiu: tenta de novo no proximo
		auto failed{ 3 };
		g_textures.compare_exchange_strong( failed, 0 );
	}

	std::uintptr_t hook_material( )
	{
		const auto pattern = g_pattern.load( std::memory_order_acquire );
		if ( pattern < 0 || pattern >= k_patterns || !g_materials_ready.load( std::memory_order_acquire ) ) return 0;
		return g_materials[ pattern ].load( std::memory_order_acquire );
	}

} // namespace features::preview::uv_scan
