#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <core/rendering/rendering.hpp>
#include <protection/game_addresses.hpp>
#include <core/features/movement/recorder_map.hpp>

#include "../night_lights.hpp"
#include "../night_lights_table.hpp"
#include "../time_of_day.hpp"
#include "../deep_snow.hpp"
#include "postfx/postfx_vs.inc"
#include "postfx/postfx_ps_night_lights.inc"

namespace features::world::night_lights {

	namespace {

		namespace data = night_lights_data;

		// Gerenciador de dlights do client: array fixo de 32 entradas de 0x50 B
		// em manager+0x18 (find slot sub_180AE4720: r8d = 0x20). Chave casada
		// reaproveita; senao entrada expirada; senao ROUBA (so chaves >=
		// 0x64000000, menor raio) ou cai na entrada 0. Nossas chaves ficam abaixo
		// de 0x64000000 (ninguem rouba) — entao quem tem que se conter somos nos:
		// sobra sempre k_engine_reserve pro flash de tiro/explosao do jogo.
		constexpr int k_engine_entries{ 32 };
		constexpr int k_engine_reserve{ 6 };
		constexpr std::size_t k_slot_count{ 24 };
		// 4 bytes imprimiveis (mesmo motivo do dlight: nada de byte nulo na chave).
		constexpr char k_slot_suffix[] = "0123456789ABCDEFGHIJKLMN";
		static_assert( sizeof( k_slot_suffix ) - 1 >= k_slot_count );
		constexpr std::uint32_t k_key_base{ 0x4E4C5400u };   // 'N' 'L' 'T' + sufixo
		constexpr float k_entry_lifetime{ 5.0f };
		constexpr std::uintptr_t k_min_ptr{ 0x10000000ull };
		constexpr std::uintptr_t k_max_ptr{ 0x7FFFFFFFFFFFull };
		// Escala da cor do objeto de luz: o dlight branco 255 (expoente 5) dos
		// players sai como 32 * raio por canal. Lampada = metade disso por
		// unidade de "brightness" (calibrar em jogo pelo slider).
		constexpr float k_color_scale{ 16.0f };
		constexpr float k_fade_seconds{ 0.6f };

		[[nodiscard]] bool valid_ptr( std::uintptr_t p ) { return p >= k_min_ptr && p <= k_max_ptr; }

		[[nodiscard]] std::uint32_t slot_key( std::size_t slot )
		{
			return k_key_base | static_cast<std::uint32_t>( static_cast<std::uint8_t>( k_slot_suffix[ slot ] ) );
		}

		struct map_light
		{
			math::vector3 pos{};
			std::array<float, 3> color{ 1.0f, 1.0f, 1.0f };   // linear 0..1 (fixture usa a cor do menu)
			float radius{ 300.0f };                            // antes do "range" do menu
			float weight{ 1.0f };
			float seed{};
			bool fixture{};
			bool user_color{};
			bool fill{};                                       // preenchimento do mapa sem lampada perto                                 // lampada quente: usa a "lamp color" do menu
			float presence{};                                  // fade 0..1
			int slot{ -1 };
			float size{};                                      // luminaria (u); 0 = sem corpo visivel
			math::vector3 anchor{};                            // centro da lampada (ou da luz do mapa, se fill)
			bool placed{};                                     // pos ja calculada pela parede (traces)
			bool los{ true };                                  // camera ve a luz (trace; otimista ate medir)
			float gpu_presence{};                              // fade no pass de shader (alem das dlights)
			unsigned los_frame{};                              // frame da ultima medicao (0 = nunca)
		};

		struct slot_state
		{
			int light{ -1 };
			std::uintptr_t entry{};
			std::atomic<std::uintptr_t> scene_object{};
			std::atomic<float> r{}, g{}, b{};
		};

		std::mutex g_mutex{};
		std::vector<map_light> g_lights{};
		std::string g_map{};
		bool g_map_loaded{};
		bool g_table_found{};
		int g_fixture_count{};
		std::array<slot_state, k_slot_count> g_slots{};
		std::uintptr_t g_manager{};
		std::chrono::steady_clock::time_point g_last{};
		float g_night{};
		double g_clock{};
		std::chrono::steady_clock::time_point g_next_log{};
		// Nome lido do motor quando o level_initialization nao rodou (amphs
		// injetado com o mapa ja carregado: s_map_name fica vazio ate o proximo mapa).
		std::string g_engine_map{};
		std::chrono::steady_clock::time_point g_next_map_probe{};


		unsigned g_los_clock{};

		// ── luzes de shader (alem das 32 entradas do motor) ──
		// Thread do jogo publica; o pass do meio do frame (postfx_depth) le.
		constexpr int k_gpu_max = 96;   // = MAX_LIGHTS do postfx_ps_night_lights.hlsl
		struct gpu_light
		{
			float pos[ 3 ];
			float radius;          // 0 = so emissao (luz vem da dlight)
			float color[ 3 ];      // sem fade
			float emit;            // forca da emissao do corpo (fade)
			float anchor[ 3 ];     // centro da luminaria
			float emit_radius;     // 0 = sem corpo
			float light_fade;      // fade da luz deste pass
		};
		struct gpu_frame
		{
			int count{};
			std::array<gpu_light, k_gpu_max> lights{};
			std::array<float, 3> comp{ 1.0f, 1.0f, 1.0f };
			float gain{ 1.0f };
			float glow{ 1.0f };
		};
		std::mutex g_gpu_mutex{};
		gpu_frame g_gpu{};
		std::atomic<bool> g_gpu_wanted{};

		// Espelho do cbuffer NightCB (b0) do shader.
		struct night_cb
		{
			float info[ 4 ];
			float comp[ 4 ];
			float glow[ 4 ];
			float lights[ k_gpu_max * 4 ][ 4 ];
		};
		static_assert( sizeof( night_cb ) == ( 3 + k_gpu_max * 4 ) * 16 );

		// Recursos D3D (render thread).
		struct gpu_res
		{
			ID3D11Device* device{};
			ID3D11VertexShader* vs{};
			ID3D11PixelShader* ps{};
			ID3D11Buffer* cb{};
			ID3D11BlendState* blend{};
			ID3D11RasterizerState* raster{};
			bool failed{};
		} g_res{};

		template <typename T> void release( T*& p ) { if ( p ) { p->Release( ); p = nullptr; } }
		void release_res( )
		{
			release( g_res.vs ); release( g_res.ps ); release( g_res.cb ); release( g_res.blend ); release( g_res.raster );
			g_res.device = nullptr;
			g_res.failed = false;
		}

		std::atomic<int> g_st_map_lights{ -1 };
		std::atomic<int> g_st_fixtures{};
		std::atomic<int> g_st_active{};
		std::atomic<int> g_st_budget{};
		std::atomic<float> g_st_night{};

		[[nodiscard]] float finite_or( float v, float fallback ) { return std::isfinite( v ) ? v : fallback; }

		[[nodiscard]] bool same_name( std::string_view a, std::string_view b )
		{
			if ( a.size( ) != b.size( ) ) return false;
			for ( std::size_t i = 0; i < a.size( ); ++i )
			{
				const auto ca = static_cast<char>( std::tolower( static_cast<unsigned char>( a[ i ] ) ) );
				const auto cb = static_cast<char>( std::tolower( static_cast<unsigned char>( b[ i ] ) ) );
				if ( ca != cb ) return false;
			}
			return true;
		}

		[[nodiscard]] std::string leaf_name( const std::string& path )
		{
			const auto leaf = path.find_last_of( "/\\" );
			auto name = leaf == std::string::npos ? path : path.substr( leaf + 1 );
			if ( name.size( ) > 4 && same_name( std::string_view( name ).substr( name.size( ) - 4 ), ".vpk" ) ) name.resize( name.size( ) - 4 );
			return name;
		}

		[[nodiscard]] std::string current_map( std::chrono::steady_clock::time_point now )
		{
			const auto& hooked = rendering::g_widgets.s_map_name;
			if ( !hooked.empty( ) ) return leaf_name( hooked );
			if ( g_engine_map.empty( ) && now >= g_next_map_probe )
			{
				g_next_map_probe = now + std::chrono::seconds( 1 );
				char name[ 129 ]{};
				if ( movement::recorder::native::read_current_map( addresses::globals::source2engine_to_client, name, sizeof( name ) ) && name[ 0 ] )
				{
					g_engine_map = leaf_name( name );
					diag::writef( diag::level::info, "[night lights] map resolved from engine: %s", g_engine_map.c_str( ) );
				}
			}
			return g_engine_map;
		}

		// Olho e frente da camera tirados da matriz mundo->clip da TELA (a mesma
		// que desenha o mundo). Nao usar g_view.origin( ): vem do hook de
		// render_view, que roda pra varias views (3D skybox...) e fica com a
		// ultima — teste 10-12: tochas a ~250 u apareciam como "1300u hidden".
		// Olho = ponto com clip x = y = w = 0 (3 planos, Cramer).
		[[nodiscard]] bool camera_from_matrix( math::vector3& eye, math::vector3& fwd )
		{
			if ( !systems::g_view.has_camera( ) ) return false;
			const auto m = systems::g_view.matrix( );
			const double a[ 3 ][ 3 ]{ { m[ 0 ][ 0 ], m[ 0 ][ 1 ], m[ 0 ][ 2 ] },
									 { m[ 1 ][ 0 ], m[ 1 ][ 1 ], m[ 1 ][ 2 ] },
									 { m[ 3 ][ 0 ], m[ 3 ][ 1 ], m[ 3 ][ 2 ] } };
			const double b[ 3 ]{ -m[ 0 ][ 3 ], -m[ 1 ][ 3 ], -m[ 3 ][ 3 ] };
			const auto det3 = []( const double x[ 3 ][ 3 ] ) {
				return x[ 0 ][ 0 ] * ( x[ 1 ][ 1 ] * x[ 2 ][ 2 ] - x[ 1 ][ 2 ] * x[ 2 ][ 1 ] )
					 - x[ 0 ][ 1 ] * ( x[ 1 ][ 0 ] * x[ 2 ][ 2 ] - x[ 1 ][ 2 ] * x[ 2 ][ 0 ] )
					 + x[ 0 ][ 2 ] * ( x[ 1 ][ 0 ] * x[ 2 ][ 1 ] - x[ 1 ][ 1 ] * x[ 2 ][ 0 ] ); };
			const auto det = det3( a );
			if ( !( std::fabs( det ) > 1e-12 ) ) return false;
			double r[ 3 ]{};
			for ( int c = 0; c < 3; ++c )
			{
				double t[ 3 ][ 3 ];
				for ( int i = 0; i < 3; ++i )
					for ( int j = 0; j < 3; ++j ) t[ i ][ j ] = j == c ? b[ i ] : a[ i ][ j ];
				r[ c ] = det3( t ) / det;
			}
			const auto len = std::sqrt( a[ 2 ][ 0 ] * a[ 2 ][ 0 ] + a[ 2 ][ 1 ] * a[ 2 ][ 1 ] + a[ 2 ][ 2 ] * a[ 2 ][ 2 ] );
			if ( !( len > 1e-9 ) || !std::isfinite( r[ 0 ] ) || !std::isfinite( r[ 1 ] ) || !std::isfinite( r[ 2 ] ) ) return false;
			eye = { static_cast<float>( r[ 0 ] ), static_cast<float>( r[ 1 ] ), static_cast<float>( r[ 2 ] ) };
			fwd = { static_cast<float>( a[ 2 ][ 0 ] / len ), static_cast<float>( a[ 2 ][ 1 ] / len ), static_cast<float>( a[ 2 ][ 2 ] / len ) };
			return true;
		}

		[[nodiscard]] float dist_sq( const math::vector3& a, const math::vector3& b )
		{
			const auto dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
			return dx * dx + dy * dy + dz * dz;
		}

		// Monta a lista do mapa a partir da tabela gerada. Regras (por que):
		//  * entidade FRIA (azulada) = luz do dia entrando por janela/porta ou
		//    preenchimento de ceu; de noite ela apagaria, entao fica fora.
		//  * pares de entidade colados (o mapa costuma pôr uma luz larga + uma
		//    curta no mesmo lampiao) viram uma so.
		//  * luminaria a < 80 u de uma entidade quente ja tem luz do mapeador
		//    (posicionada fora da parede) — a da malha sai.
		void load_map( const std::string& map )
		{
			g_lights.clear( );
			g_table_found = false;
			g_fixture_count = 0;

			const data::map_entry* entry{};
			for ( const auto& m : data::k_maps )
			{
				if ( m.name && same_name( m.name, map ) )
				{
					entry = &m;
					break;
				}
			}

			if ( !entry || !entry->lights )
			{
				diag::writef( diag::level::info, "[night lights] map '%s' not in table (%zu maps)", map.c_str( ), std::size( data::k_maps ) );
				return;
			}
			g_table_found = true;

			std::vector<map_light> entities{};
			std::vector<map_light> fixtures{};
			int skipped_cold = 0;
			for ( std::uint16_t i = 0; i < entry->count; ++i )
			{
				const auto& src = entry->lights[ i ];
				if ( !std::isfinite( src.x ) || !std::isfinite( src.y ) || !std::isfinite( src.z ) ) continue;

				map_light l{};
				l.pos = { src.x, src.y, src.z };
				l.seed = std::fmod( std::fabs( src.x * 0.0137f + src.y * 0.0291f + src.z * 0.0071f ), 1.0f );

				if ( src.kind == data::k_fixture )
				{
					l.fixture = true;
					l.size = finite_or( src.size, 16.0f );
					l.anchor = l.pos;
					// Cor da tabela = da luz do mapa mais perto (ou 3000 K). Quente =
					// segue o menu; fria (tubo fluorescente) fica com a propria.
					l.color = { std::clamp( src.r, 0.0f, 1.0f ), std::clamp( src.g, 0.0f, 1.0f ), std::clamp( src.b, 0.0f, 1.0f ) };
					l.user_color = src.r >= src.b * 1.08f;
					l.radius = std::clamp( 240.0f + finite_or( src.size, 0.0f ) * 2.0f, 240.0f, 420.0f );
					l.weight = 1.0f;
					fixtures.push_back( l );
					continue;
				}

				if ( !( src.r >= src.b * 1.08f ) )
				{
					++skipped_cold;
					continue;
				}

				l.color = { std::clamp( src.r, 0.0f, 1.0f ), std::clamp( src.g, 0.0f, 1.0f ), std::clamp( src.b, 0.0f, 1.0f ) };
				const auto range = src.range > 1.0f ? src.range : 600.0f;
				l.radius = std::clamp( range * 0.5f, 180.0f, 520.0f );
				l.weight = std::clamp( 0.55f + 0.35f * std::log2( 1.0f + std::max( src.intensity, 0.0f ) ), 0.45f, 1.4f );
				// Luz de area/spot do mapa encosta na parede/teto: 12 u pra fora
				// (a dlight do motor e omni; dentro da parede so acenderia o outro lado).
				if ( src.kind == data::k_spot )
				{
					l.pos.x += src.dx * 12.0f;
					l.pos.y += src.dy * 12.0f;
					l.pos.z += src.dz * 12.0f;
				}

				bool merged = false;
				for ( auto& e : entities )
				{
					if ( dist_sq( e.pos, l.pos ) < 32.0f * 32.0f )
					{
						if ( l.radius > e.radius ) { e.radius = l.radius; e.color = l.color; }
						e.weight = std::max( e.weight, l.weight );
						merged = true;
						break;
					}
				}
				if ( !merged ) entities.push_back( l );
			}

			// Luminarias coladas (cartao + corpo do mesmo lampiao) viram uma so.
			std::vector<map_light> lamps{};
			for ( const auto& f : fixtures )
			{
				bool dup = false;
				for ( const auto& o : lamps ) dup |= dist_sq( o.pos, f.pos ) < 40.0f * 40.0f;
				if ( !dup ) lamps.push_back( f );
			}

			// Entidade quente com luminaria a <= 96 u = a luz DAQUELA lampada: fica
			// (posicao do mapeador, fora da parede) com prioridade de lampada, e a
			// luminaria sai. Sem luminaria perto = preenchimento de interior (luz
			// "de onde nao tem nada" + vaza parede) => so com "fill lights".
			std::vector<char> used( lamps.size( ), 0 );
			int matched = 0, fills = 0;
			for ( auto& e : entities )
			{
				int best = -1;
				float best_d = 96.0f * 96.0f;
				for ( std::size_t j = 0; j < lamps.size( ); ++j )
				{
					const auto d = dist_sq( e.pos, lamps[ j ].pos );
					if ( d <= best_d ) { best_d = d; best = static_cast<int>( j ); }
				}
				if ( best >= 0 )
				{
					used[ static_cast<std::size_t>( best ) ] = 1;
					e.fixture = true;
					e.user_color = true;
					const auto& lamp = lamps[ static_cast<std::size_t>( best ) ];
					e.radius = std::min( std::max( e.radius, lamp.radius ), 450.0f );
					// Teste 10-11: luz colada na parede (centro da lanterna OU posicao do
					// mapeador) = ponto claro atras da lanterna + vaza pro outro lado.
					// A posicao final sai do place_light( ) (na frente da lampada).
					e.size = lamp.size;
					// Ancora = a lampada; place_light( ) poe a luz NA FRENTE dela.
					e.anchor = lamp.pos;
					e.pos = lamp.pos;
					++matched;
				}
				else
				{
					e.fill = true;
					e.anchor = e.pos;
					e.placed = true;   // preenchimento fica onde o mapeador pos
					e.weight *= 0.6f;
					++fills;
				}
				g_lights.push_back( e );
			}
			for ( std::size_t j = 0; j < lamps.size( ); ++j )
			{
				if ( used[ j ] ) continue;
				g_lights.push_back( lamps[ j ] );
			}
			g_fixture_count = matched + static_cast<int>( std::count( used.begin( ), used.end( ), 0 ) );

			diag::writef( diag::level::info, "[night lights] map '%s': %zu lights (%d lamps = %d with map light + %d mesh only, %d fill, %d cold skipped, table %u)",
						  map.c_str( ), g_lights.size( ), g_fixture_count, matched, g_fixture_count - matched, fills, skipped_cold, static_cast<unsigned>( entry->count ) );
		}

		void reset_slot( slot_state& s )
		{
			s.light = -1;
			s.entry = 0;
			s.scene_object.store( 0, std::memory_order_release );
			s.r.store( 0.0f, std::memory_order_relaxed );
			s.g.store( 0.0f, std::memory_order_relaxed );
			s.b.store( 0.0f, std::memory_order_relaxed );
		}

		void retire_slot( std::size_t index )
		{
			auto& s = g_slots[ index ];
			if ( s.light >= 0 && static_cast<std::size_t>( s.light ) < g_lights.size( ) )
			{
				g_lights[ static_cast<std::size_t>( s.light ) ].slot = -1;
			}

			const auto key = slot_key( index );
			if ( valid_ptr( g_manager ) && valid_ptr( s.entry )
				 && memory::safe_read<std::uint32_t>( s.entry + 0x24 ).value_or( 0 ) == key )
			{
				// Alocar a chave de novo zera a entrada e solta o scene object dela
				// (sub_180AE4490), sob o lock do gerenciador.
				if ( const auto alloc_light = PATTERN( patterns::dynamic_light_alloc ) )
				{
					(void) memory::call<std::uintptr_t>( alloc_light, g_manager, key, 0 );
				}
			}
			reset_slot( s );
		}

		void retire_all( )
		{
			for ( std::size_t i = 0; i < k_slot_count; ++i )
			{
				if ( g_slots[ i ].entry ) retire_slot( i );
				else reset_slot( g_slots[ i ] );
			}
			for ( auto& l : g_lights ) l.slot = -1;
		}

		void forget_all( )
		{
			for ( auto& s : g_slots ) reset_slot( s );
			for ( auto& l : g_lights ) { l.slot = -1; l.presence = 0.0f; }
		}

		// Tint final da geometria (world color do menu x time of day). Todo
		// albedo do mundo sai multiplicado por isso — inclusive a NOSSA luz —
		// entao a cor da lampada e dividida por ele (senao o laranja vira cinza
		// azulado debaixo do tint de noite).
		[[nodiscard]] std::array<float, 3> world_tint( )
		{
			const auto& sc = settings::g_world.m_scene;
			std::array<float, 3> t{ 1.0f, 1.0f, 1.0f };
			if ( sc.world_setting.value )
			{
				const auto c = sc.world_color.value;
				t = { c.r / 255.0f, c.g / 255.0f, c.b / 255.0f };
			}
			if ( time_of_day::active( ) )
			{
				t = time_of_day::tint( t, time_of_day::current( ).world );
			}
			return t;
		}

		// Auto: quanto o mundo esta escuro (luma do tint). Dia/por do sol ~0,8+
		// => 0; noite 0,45 => 1.
		[[nodiscard]] float night_target( const std::array<float, 3>& tint )
		{
			const auto& sc = settings::g_world.m_scene;
			if ( !sc.night_lights.value ) return 0.0f;
			if ( sc.night_lights_mode.value == 1 ) return 1.0f;
			const auto l = 0.2126f * tint[ 0 ] + 0.7152f * tint[ 1 ] + 0.0722f * tint[ 2 ];
			return std::clamp( ( 0.80f - l ) / 0.30f, 0.0f, 1.0f );
		}

		[[nodiscard]] float flicker( const map_light& l, float amount )
		{
			if ( amount <= 0.0f ) return 1.0f;
			const auto t = static_cast<float>( g_clock );
			const auto s = l.seed * 6.2831853f;
			const auto a = 0.5f + 0.5f * std::sin( t * 8.7f + s * 3.0f );
			const auto b = 0.5f + 0.5f * std::sin( t * 2.3f + s );
			const auto c = 0.5f + 0.5f * std::sin( t * 17.1f + s * 7.0f );
			const auto k = l.fixture ? 1.0f : 0.35f;   // chama de lampiao > lampada do mapa
			return 1.0f - amount * k * ( 0.10f * a * b + 0.05f * c );
		}

		[[nodiscard]] std::uint8_t to_byte( float v ) { return static_cast<std::uint8_t>( std::clamp( v * 255.0f + 0.5f, 0.0f, 255.0f ) ); }

		// Luz de lampada de parede: a dlight do motor nao tem sombra e e uma esfera.
		// Colada na parede (centro da lanterna ou posicao do mapeador) o ponto
		// mais claro fica na parede ATRAS da lanterna, a frente da lanterna fica
		// escura e a luz vaza pro outro lado. Entao: acha a parede mais perto
		// (8 traces horizontais de ate 72 u a partir da lampada, so superficie
		// vertical) e poe a luz 32 u NA FRENTE da lampada, 6 u abaixo. Sem parede
		// (lustre/poste) = 8 u abaixo do centro. Thread do jogo, uma vez por luz.
		void place_light( map_light& l, std::uintptr_t skip )
		{
			l.placed = true;
			const auto& a = l.anchor;
			float best = 1e9f;
			math::vector3 normal{};
			for ( int i = 0; i < 8; ++i )
			{
				const auto ang = static_cast<float>( i ) * 0.785398f;
				const math::vector3 end{ a.x + std::cos( ang ) * 72.0f, a.y + std::sin( ang ) * 72.0f, a.z };
				const auto tr = systems::g_tracing.trace( a, end, skip, 0x1c3003 );
				if ( !( tr.fraction < 1.0f ) || !std::isfinite( tr.normal.x ) ) continue;
				const auto d = tr.fraction * 72.0f;
				// < 1.5 u = comecou dentro do corpo da lampada / parede: ignora.
				if ( d < 1.5f || std::fabs( tr.normal.z ) > 0.45f ) continue;
				if ( d < best ) { best = d; normal = tr.normal; }
			}
			if ( best > 72.0f )
			{
				l.pos = { a.x, a.y, a.z - 8.0f };
				return;
			}
			const auto hl = std::sqrt( normal.x * normal.x + normal.y * normal.y );
			if ( hl < 0.3f ) { l.pos = { a.x, a.y, a.z - 8.0f }; return; }
			const math::vector3 n{ normal.x / hl, normal.y / hl, 0.0f };
			// 32 u (era 24): mais longe da parede = ponto quente menor atras da
			// lampada, a luz "sai" dela (teste 10-12).
			math::vector3 target{ a.x + n.x * 32.0f, a.y + n.y * 32.0f, a.z - 6.0f };
			// Nao atravessa nada no caminho (beiral, porta aberta...).
			const auto tr = systems::g_tracing.trace( a, target, skip, 0x1c3003 );
			if ( tr.fraction < 1.0f && tr.fraction * 24.0f > 1.5f )
			{
				const auto k = std::max( 0.0f, tr.fraction - 0.15f );
				target = { a.x + ( target.x - a.x ) * k, a.y + ( target.y - a.y ) * k, a.z + ( target.z - a.z ) * k };
			}
			l.pos = target;
		}

		bool submit( std::size_t index, const map_light& l, float radius, const std::array<float, 3>& color, std::uintptr_t alloc_light, float curtime )
		{
			auto& s = g_slots[ index ];
			const auto key = slot_key( index );
			const auto entry_key = valid_ptr( s.entry ) ? memory::safe_read<std::uint32_t>( s.entry + 0x24 ).value_or( 0 ) : 0u;
			if ( entry_key != key )
			{
				s.scene_object.store( 0, std::memory_order_release );
				s.entry = memory::call<std::uintptr_t>( alloc_light, g_manager, key, 0 );
			}
			if ( !valid_ptr( s.entry ) )
			{
				s.entry = 0;
				return false;
			}

			// Cor "crua" da entrada (RGBExp32) so pro frame antes do motor criar o
			// objeto de luz; a cor de verdade vai pelo apply_scene_color.
			const auto peak = std::max( { color[ 0 ], color[ 1 ], color[ 2 ], 1e-6f } );
			const auto packed = static_cast<std::uint32_t>( to_byte( color[ 0 ] / peak ) )
				| ( static_cast<std::uint32_t>( to_byte( color[ 1 ] / peak ) ) << 8u )
				| ( static_cast<std::uint32_t>( to_byte( color[ 2 ] / peak ) ) << 16u )
				| ( 4u << 24u );

			const auto ok = memory::safe_write<math::vector3>( s.entry + 0x04, l.pos )
				&& memory::safe_write<float>( s.entry + 0x10, radius )
				&& memory::safe_write<std::uint32_t>( s.entry + 0x14, packed )
				&& memory::safe_write<float>( s.entry + 0x18, curtime + k_entry_lifetime )
				&& memory::safe_write<float>( s.entry + 0x1C, 0.0f );
			if ( !ok )
			{
				reset_slot( s );
				return false;
			}

			s.r.store( color[ 0 ], std::memory_order_relaxed );
			s.g.store( color[ 1 ], std::memory_order_relaxed );
			s.b.store( color[ 2 ], std::memory_order_relaxed );
			s.scene_object.store( memory::safe_read<std::uintptr_t>( s.entry + 0x48 ).value_or( 0 ), std::memory_order_release );
			return true;
		}

	} // namespace

	void on_frame_stage( int player_dlight_entries )
	{
		const std::scoped_lock lock( g_mutex );
		const auto& cfg = settings::g_world.m_scene;

		const auto now = std::chrono::steady_clock::now( );
		auto dt = g_last.time_since_epoch( ).count( ) ? std::chrono::duration<float>( now - g_last ).count( ) : 0.0f;
		g_last = now;
		if ( !( dt >= 0.0f ) || dt > 0.5f ) dt = 0.0f;
		g_clock = std::fmod( g_clock + dt, 3600.0 );

		// Mapa: s_map_name e escrito no level_initialization (mesma thread);
		// vazio (injetado no meio do mapa) = le do motor.
		const auto map = current_map( now );
		if ( !g_map_loaded || map != g_map )
		{
			retire_all( );
			g_map = map;
			g_map_loaded = true;
			if ( map.empty( ) ) { g_lights.clear( ); g_table_found = false; g_fixture_count = 0; }
			else load_map( map );
			g_st_map_lights.store( g_table_found ? static_cast<int>( g_lights.size( ) ) : -1, std::memory_order_relaxed );
			g_st_fixtures.store( g_fixture_count, std::memory_order_relaxed );
		}

		const auto tint = world_tint( );
		const auto target = night_target( tint );
		// Acende/apaga em ~1 s (segue o fade do time of day).
		const auto k = dt > 0.0f ? 1.0f - std::exp( -dt * 3.0f ) : 1.0f;
		g_night += ( target - g_night ) * k;
		if ( target <= 0.0f && g_night < 0.004f ) g_night = 0.0f;
		g_st_night.store( g_night, std::memory_order_relaxed );

		bool any_slot = false;
		for ( const auto& s : g_slots ) any_slot |= s.entry != 0 || s.light >= 0;
		if ( g_night <= 0.0f && !any_slot )
		{
			g_gpu_wanted.store( false, std::memory_order_release );
			g_st_active.store( 0, std::memory_order_relaxed );
			g_st_budget.store( 0, std::memory_order_relaxed );
			return;
		}

		const auto manager_slot = PATTERN( patterns::dynamic_light_manager );
		const auto manager = manager_slot ? memory::safe_read<std::uintptr_t>( manager_slot ).value_or( 0 ) : 0;
		const auto alloc_light = PATTERN( patterns::dynamic_light_alloc );
		const auto light_time = PATTERN( patterns::dynamic_light_time );
		if ( !valid_ptr( manager ) || !alloc_light || !light_time )
		{
			if ( manager == g_manager && valid_ptr( manager ) ) retire_all( );
			else forget_all( );
			g_manager = 0;
			g_st_active.store( 0, std::memory_order_relaxed );
			return;
		}
		if ( manager != g_manager )
		{
			// Gerenciador refeito (troca de mapa): entradas antigas morreram junto.
			forget_all( );
			g_manager = manager;
		}

		auto budget = std::clamp( cfg.night_lights_count.value, 4, static_cast<int>( k_slot_count ) );
		budget = std::min( budget, k_engine_entries - k_engine_reserve - std::max( player_dlight_entries, 0 ) );
		if ( g_night <= 0.0f || !systems::g_view.has_camera( ) ) budget = 0;
		budget = std::max( budget, 0 );
		g_st_budget.store( budget, std::memory_order_relaxed );

		const auto range_scale = std::clamp( finite_or( cfg.night_lights_range.value, 1.0f ), 0.3f, 3.0f );
		const auto fill_on = cfg.night_lights_fill.value;

		// Escolha: as `budget` luzes com mais peso/distancia. Quem ja esta acesa
		// ganha 35% (histerese: andando entre duas lampadas nada pisca).
		std::vector<std::pair<float, int>> ranked{};
		std::vector<int> gpu_pick{};
		if ( budget > 0 && !g_lights.empty( ) )
		{
			math::vector3 cam{}, fwd{};
			const bool has_fwd = camera_from_matrix( cam, fwd );
			ranked.reserve( g_lights.size( ) );
			for ( std::size_t i = 0; i < g_lights.size( ); ++i )
			{
				const auto& l = g_lights[ i ];
				if ( l.fill && !fill_on ) continue;
				const auto radius = l.radius * range_scale;
				const auto d = std::sqrt( dist_sq( cam, l.pos ) );
				if ( d > radius + 4000.0f ) continue;   // acende antes de chegar (teste 10-12)
				auto score = l.weight * radius / ( d + 150.0f );
				// Atras da camera vale menos (a poca de luz no chao a frente e o que aparece).
				if ( has_fwd && d > radius * 0.5f )
				{
					const auto inv = 1.0f / std::max( d, 1.0f );
					const auto facing = ( ( l.pos.x - cam.x ) * fwd.x + ( l.pos.y - cam.y ) * fwd.y + ( l.pos.z - cam.z ) * fwd.z ) * inv;
					score *= 0.55f + 0.45f * std::clamp( facing + 0.3f, 0.0f, 1.0f );
				}
				if ( l.slot >= 0 ) score *= 1.35f;
				ranked.emplace_back( score, static_cast<int>( i ) );
			}

			// Linha de visao (teste 10-11 na base TR: vagas iam pra luzes atras de
			// predios enquanto as lanternas na frente ficavam apagadas). As 160
			// melhores por distancia sao medidas em rodizio, 24 traces por frame
			// (a mais antiga primeiro).
			++g_los_clock;
			const auto top = std::min( ranked.size( ), std::size_t{ 160 } );
			std::partial_sort( ranked.begin( ), ranked.begin( ) + static_cast<std::ptrdiff_t>( top ), ranked.end( ),
							   []( const auto& a, const auto& b ) { return a.first > b.first; } );
			{
				std::vector<int> stale{};
				stale.reserve( top );
				for ( std::size_t k = 0; k < top; ++k ) stale.push_back( ranked[ k ].second );
				std::sort( stale.begin( ), stale.end( ), []( int a, int b ) {
					return g_lights[ static_cast<std::size_t>( a ) ].los_frame < g_lights[ static_cast<std::size_t>( b ) ].los_frame; } );
				const auto skip = systems::g_local.get( ).view_pawn( );
				for ( std::size_t k = 0; k < stale.size( ) && k < 24; ++k )
				{
					auto& l = g_lights[ static_cast<std::size_t>( stale[ k ] ) ];
					if ( l.los_frame == g_los_clock ) continue;
					const auto tr = systems::g_tracing.trace( cam, l.pos, skip, 0x1c3003 );
					const auto d = std::sqrt( dist_sq( cam, l.pos ) );
					// Bateu a menos de 24 u da luz = parede/lampada dela mesma: visivel.
					l.los = !( tr.fraction < 1.0f ) || d * ( 1.0f - tr.fraction ) < 24.0f;
					l.los_frame = g_los_clock;
				}
			}
			// Shader: escolhe por DISTANCIA, escondida ou nao (teste 10-12: luz
			// acendendo na cara ao entrar no comodo). O pass tem N.L sem wrap +
			// sombra de contato, entao luz atras da parede nao vaza como a dlight.
			std::vector<std::pair<float, int>> by_distance( ranked.begin( ), ranked.begin( ) + static_cast<std::ptrdiff_t>( top ) );
			for ( auto& r : by_distance )
				if ( g_lights[ static_cast<std::size_t>( r.second ) ].gpu_presence > 0.0f ) r.first *= 1.25f;   // histerese
			std::sort( by_distance.begin( ), by_distance.end( ), []( const auto& a, const auto& b ) { return a.first > b.first; } );

			// Dlight do motor: escondida longe NAO acende nem com vaga sobrando: dlight nao tem
			// sombra, entao luz atras da parede aparece do lado de ca (teste 10-11
			// 22:42: "luz indo atras do lugar"). Perto (< raio/2) = esquina: fica.
			for ( std::size_t k = 0; k < top; ++k )
			{
				const auto& l = g_lights[ static_cast<std::size_t>( ranked[ k ].second ) ];
				if ( l.los ) continue;
				const auto d = std::sqrt( dist_sq( cam, l.pos ) );
				ranked[ k ].first = d < l.radius * range_scale * 0.5f ? ranked[ k ].first * 0.6f : -1.0f;
			}
			ranked.resize( top );
			std::erase_if( ranked, []( const auto& r ) { return r.first < 0.0f; } );
			std::sort( ranked.begin( ), ranked.end( ), []( const auto& a, const auto& b ) { return a.first > b.first; } );
			const auto keep = std::min( ranked.size( ), static_cast<std::size_t>( budget ) );
			ranked.resize( keep );
			// Shader: o resto (por distancia), menos quem ficou com dlight.
			std::vector<char> on_engine( g_lights.size( ), 0 );
			for ( const auto& r : ranked ) on_engine[ static_cast<std::size_t>( r.second ) ] = 1;
			for ( const auto& r : by_distance )
			{
				if ( gpu_pick.size( ) >= static_cast<std::size_t>( k_gpu_max ) ) break;
				if ( !on_engine[ static_cast<std::size_t>( r.second ) ] ) gpu_pick.push_back( r.second );
			}
		}

		// Fade: escolhida sobe, o resto desce; zerou = devolve a entrada.
		const auto step = dt > 0.0f ? dt / k_fade_seconds : 1.0f;
		std::vector<char> chosen( g_lights.size( ), 0 );
		for ( const auto& r : ranked ) chosen[ static_cast<std::size_t>( r.second ) ] = 1;
		std::vector<char> chosen_gpu( g_lights.size( ), 0 );
		for ( const auto i : gpu_pick ) chosen_gpu[ static_cast<std::size_t>( i ) ] = 1;
		for ( std::size_t i = 0; i < g_lights.size( ); ++i )
		{
			auto& l = g_lights[ i ];
			l.gpu_presence = std::clamp( l.gpu_presence + ( chosen_gpu[ i ] ? step : -step ), 0.0f, 1.0f );
		}
		for ( std::size_t i = 0; i < g_lights.size( ); ++i )
		{
			auto& l = g_lights[ i ];
			l.presence = std::clamp( l.presence + ( chosen[ i ] ? step : -step ), 0.0f, 1.0f );
			if ( l.presence <= 0.0f && l.slot >= 0 )
			{
				retire_slot( static_cast<std::size_t>( l.slot ) );
			}
		}
		// Slot de luz que sumiu da lista (troca de mapa no meio) = devolve.
		for ( std::size_t i = 0; i < k_slot_count; ++i )
		{
			const auto li = g_slots[ i ].light;
			if ( li >= 0 && ( static_cast<std::size_t>( li ) >= g_lights.size( ) || g_lights[ static_cast<std::size_t>( li ) ].slot != static_cast<int>( i ) ) )
			{
				g_slots[ i ].light = -1;
				retire_slot( i );
			}
		}
		// Escolhidas sem slot pegam um livre (se a fila de fade-out lotar, esperam).
		// Folga de 2 so pro fade de saida, sem nunca comer as 4 ultimas do motor.
		const auto hold_cap = std::max( 0, std::min( budget + 2, k_engine_entries - 4 - std::max( player_dlight_entries, 0 ) ) );
		int used = 0;
		for ( const auto& s : g_slots ) used += s.light >= 0;
		for ( const auto& r : ranked )
		{
			auto& l = g_lights[ static_cast<std::size_t>( r.second ) ];
			if ( l.slot >= 0 ) continue;
			if ( used >= hold_cap ) break;
			for ( std::size_t i = 0; i < k_slot_count; ++i )
			{
				if ( g_slots[ i ].light >= 0 ) continue;
				g_slots[ i ].light = r.second;
				l.slot = static_cast<int>( i );
				++used;
				break;
			}
		}

		float curtime{};
		memory::call<float*>( light_time, &curtime, 0 );

		// Posiciona (traces) as que vao acender agora; no maximo 6 por frame.
		{
			const auto skip = systems::g_local.get( ).view_pawn( );
			int placed_now = 0;
			for ( const auto& sl : g_slots )
			{
				if ( sl.light < 0 || placed_now >= 6 ) continue;
				auto& l = g_lights[ static_cast<std::size_t>( sl.light ) ];
				if ( l.placed ) continue;
				place_light( l, skip );
				++placed_now;
			}
			for ( const auto i : gpu_pick )
			{
				if ( placed_now >= 16 ) break;
				auto& l = g_lights[ static_cast<std::size_t>( i ) ];
				if ( l.placed ) continue;
				place_light( l, skip );
				++placed_now;
			}
		}

		const auto glow_amount = std::clamp( finite_or( cfg.night_lights_glow.value, 1.0f ), 0.0f, 3.0f );

		const auto brightness = std::clamp( finite_or( cfg.night_lights_brightness.value, 1.0f ), 0.0f, 6.0f );
		const auto flicker_amount = std::clamp( finite_or( cfg.night_lights_flicker.value, 0.0f ), 0.0f, 1.0f );
		const auto user = cfg.night_lights_color.value;
		const std::array<float, 3> lamp_color{ std::pow( user.r / 255.0f, 2.2f ), std::pow( user.g / 255.0f, 2.2f ), std::pow( user.b / 255.0f, 2.2f ) };
		std::array<float, 3> comp{};
		for ( std::size_t c = 0; c < 3; ++c ) comp[ c ] = 1.0f / std::clamp( tint[ c ], 0.25f, 1.0f );

		int active = 0;
		for ( std::size_t i = 0; i < k_slot_count; ++i )
		{
			auto& s = g_slots[ i ];
			if ( s.light < 0 ) continue;
			const auto& l = g_lights[ static_cast<std::size_t>( s.light ) ];
			const auto radius = l.radius * range_scale;
			const auto& base = l.user_color ? lamp_color : l.color;
			const auto flick = flicker( l, flicker_amount );
			const auto scale = k_color_scale * radius * l.weight * brightness * g_night * l.presence * flick;
			const std::array<float, 3> color{ base[ 0 ] * comp[ 0 ] * scale, base[ 1 ] * comp[ 1 ] * scale, base[ 2 ] * comp[ 2 ] * scale };
			if ( submit( i, l, radius, color, alloc_light, curtime ) ) ++active;
		}
		g_st_active.store( active, std::memory_order_relaxed );

		// Lista do shader: quem esta em fade no pass (inclui saindo / cruzando com a dlight).
		{
			// Cada lampada acesa (dlight OU shader) entra: o corpo dela brilha
			// (emissao) e, se for do shader, ilumina em volta.
			gpu_frame f{};
			const auto glow_on = glow_amount > 0.0f;
			for ( std::size_t i = 0; i < g_lights.size( ) && f.count < k_gpu_max; ++i )
			{
				const auto& l = g_lights[ i ];
				const auto emit = glow_on && l.size > 0.0f ? std::max( l.presence, l.gpu_presence ) : 0.0f;
				if ( l.gpu_presence <= 0.0f && emit <= 0.0f ) continue;
				const auto& base = l.user_color ? lamp_color : l.color;
				const auto k = l.weight * g_night * flicker( l, flicker_amount );
				auto& g = f.lights[ static_cast<std::size_t>( f.count++ ) ];
				g.pos[ 0 ] = l.pos.x; g.pos[ 1 ] = l.pos.y; g.pos[ 2 ] = l.pos.z;
				g.radius = l.gpu_presence > 0.0f ? l.radius * range_scale : 0.0f;
				g.color[ 0 ] = base[ 0 ] * k; g.color[ 1 ] = base[ 1 ] * k; g.color[ 2 ] = base[ 2 ] * k;
				g.emit = emit;
				g.anchor[ 0 ] = l.anchor.x; g.anchor[ 1 ] = l.anchor.y; g.anchor[ 2 ] = l.anchor.z;
				// Esfera de emissao ~ metade do tamanho da luminaria (o corpo), 6..36 u.
				g.emit_radius = l.size > 0.0f ? std::clamp( l.size * 0.5f, 6.0f, 36.0f ) : 0.0f;
				g.light_fade = l.gpu_presence;
			}
			f.comp = comp;
			f.gain = brightness;
			f.glow = glow_amount;
			g_gpu_wanted.store( f.count > 0, std::memory_order_release );
			const std::scoped_lock gpu_lock( g_gpu_mutex );
			g_gpu = f;
		}

		if ( now >= g_next_log && ( active > 0 || budget > 0 ) )
		{
			int with_scene = 0;
			for ( const auto& s : g_slots ) with_scene += s.scene_object.load( std::memory_order_relaxed ) != 0;
			diag::writef( diag::level::info, "[night lights] night=%.2f budget=%d active=%d with_scene=%d candidates=%zu player_dlights=%d tint=(%.2f %.2f %.2f)",
						  g_night, budget, active, with_scene, ranked.size( ), player_dlight_entries, tint[ 0 ], tint[ 1 ], tint[ 2 ] );
			g_next_log = now + std::chrono::seconds( 5 );
		}
	}

	void apply_scene_color( std::uintptr_t object )
	{
		if ( !object ) return;
		for ( const auto& s : g_slots )
		{
			if ( s.scene_object.load( std::memory_order_acquire ) != object ) continue;
			const math::vector3 color{ s.r.load( std::memory_order_relaxed ), s.g.load( std::memory_order_relaxed ), s.b.load( std::memory_order_relaxed ) };
			(void) memory::safe_write<math::vector3>( object + 0xE4, color );
			return;
		}
	}

	bool gpu_wanted( )
	{
		return g_gpu_wanted.load( std::memory_order_acquire ) && settings::g_world.m_scene.night_lights.value;
	}

	bool draw_gpu( const deep_snow::draw_ctx& c )
	{
		if ( !c.context || !c.device || !c.rtv || !c.lin_srv || !c.depth_cb || !c.width || !c.height ) return false;
		gpu_frame f{};
		{
			const std::scoped_lock lock( g_gpu_mutex );
			f = g_gpu;
		}
		if ( f.count <= 0 ) return false;

		if ( g_res.device != c.device )
		{
			release_res( );
			g_res.device = c.device;
		}
		if ( g_res.failed ) return false;
		if ( !g_res.ps )
		{
			D3D11_BUFFER_DESC bd{};
			bd.ByteWidth = sizeof( night_cb );
			bd.Usage = D3D11_USAGE_DYNAMIC;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			D3D11_BLEND_DESC bl{};
			auto& rt = bl.RenderTarget[ 0 ];
			rt.BlendEnable = TRUE;
			rt.SrcBlend = D3D11_BLEND_ONE; rt.DestBlend = D3D11_BLEND_ONE; rt.BlendOp = D3D11_BLEND_OP_ADD;
			rt.SrcBlendAlpha = D3D11_BLEND_ZERO; rt.DestBlendAlpha = D3D11_BLEND_ONE; rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			D3D11_RASTERIZER_DESC rd{};
			rd.FillMode = D3D11_FILL_SOLID;
			rd.CullMode = D3D11_CULL_NONE;
			rd.DepthClipEnable = TRUE;
			const bool ok = SUCCEEDED( c.device->CreateVertexShader( g_postfx_vs_bytecode, sizeof( g_postfx_vs_bytecode ), nullptr, &g_res.vs ) )
				&& SUCCEEDED( c.device->CreatePixelShader( g_postfx_ps_night_lights_bytecode, sizeof( g_postfx_ps_night_lights_bytecode ), nullptr, &g_res.ps ) )
				&& SUCCEEDED( c.device->CreateBuffer( &bd, nullptr, &g_res.cb ) )
				&& SUCCEEDED( c.device->CreateBlendState( &bl, &g_res.blend ) )
				&& SUCCEEDED( c.device->CreateRasterizerState( &rd, &g_res.raster ) );
			if ( !ok )
			{
				release_res( );
				g_res.device = c.device;
				g_res.failed = true;
				diag::writef( diag::level::warning, "[night lights] shader pass: D3D resources failed" );
				return false;
			}
			diag::writef( diag::level::info, "[night lights] shader pass ready (%d lights first frame)", f.count );
		}

		night_cb cb{};
		cb.info[ 0 ] = static_cast<float>( f.count );
		cb.info[ 1 ] = c.exposure_srv ? 1.0f : 0.0f;
		// Ganho: lampada branca peso 1 a ~0 u = ~6x a exposicao do frame no albedo.
		cb.info[ 2 ] = 6.0f * f.gain;
		cb.info[ 3 ] = 0.35f;
		cb.comp[ 0 ] = f.comp[ 0 ]; cb.comp[ 1 ] = f.comp[ 1 ]; cb.comp[ 2 ] = f.comp[ 2 ];
		cb.comp[ 3 ] = 160.0f;   // alcance da sombra de contato (u)
		// Emissao: lampada peso 1 no centro = ~16x a exposicao do frame (o bloom do jogo faz o halo).
		cb.glow[ 0 ] = 16.0f * f.glow;
		for ( int i = 0; i < f.count; ++i )
		{
			const auto& g = f.lights[ static_cast<std::size_t>( i ) ];
			auto* L = &cb.lights[ i * 4 ];
			L[ 0 ][ 0 ] = g.pos[ 0 ]; L[ 0 ][ 1 ] = g.pos[ 1 ]; L[ 0 ][ 2 ] = g.pos[ 2 ]; L[ 0 ][ 3 ] = g.radius;
			L[ 1 ][ 0 ] = g.color[ 0 ]; L[ 1 ][ 1 ] = g.color[ 1 ]; L[ 1 ][ 2 ] = g.color[ 2 ]; L[ 1 ][ 3 ] = g.emit;
			L[ 2 ][ 0 ] = g.anchor[ 0 ]; L[ 2 ][ 1 ] = g.anchor[ 1 ]; L[ 2 ][ 2 ] = g.anchor[ 2 ]; L[ 2 ][ 3 ] = g.emit_radius;
			L[ 3 ][ 0 ] = g.light_fade;
		}
		D3D11_MAPPED_SUBRESOURCE map{};
		if ( FAILED( c.context->Map( g_res.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &map ) ) ) return false;
		std::memcpy( map.pData, &cb, sizeof( cb ) );
		c.context->Unmap( g_res.cb, 0 );

		// Estado do PS/OM/RS e' salvo/restaurado por quem chama (postfx_depth).
		D3D11_VIEWPORT vp{};
		vp.Width = static_cast<float>( c.width );
		vp.Height = static_cast<float>( c.height );
		vp.MaxDepth = 1.0f;
		c.context->OMSetRenderTargets( 1, &c.rtv, nullptr );
		c.context->RSSetViewports( 1, &vp );
		c.context->RSSetState( g_res.raster );
		c.context->GSSetShader( nullptr, nullptr, 0 );
		c.context->HSSetShader( nullptr, nullptr, 0 );
		c.context->DSSetShader( nullptr, nullptr, 0 );
		c.context->VSSetShader( g_res.vs, nullptr, 0 );
		c.context->PSSetShader( g_res.ps, nullptr, 0 );
		ID3D11ShaderResourceView* srvs[ 5 ]{ c.scene_srv, nullptr, c.exposure_srv, nullptr, c.lin_srv };
		c.context->PSSetShaderResources( 0, 5, srvs );
		ID3D11SamplerState* smps[ 2 ]{ c.smp_linear, c.smp_point };
		c.context->PSSetSamplers( 0, 2, smps );
		ID3D11Buffer* cbs[ 2 ]{ g_res.cb, c.depth_cb };
		c.context->PSSetConstantBuffers( 0, 2, cbs );
		const FLOAT factor[ 4 ]{};
		c.context->OMSetBlendState( g_res.blend, factor, 0xffffffff );
		c.context->OMSetDepthStencilState( nullptr, 0 );
		c.context->IASetInputLayout( nullptr );
		c.context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
		c.context->Draw( 3, 0 );
		ID3D11ShaderResourceView* nulls[ 5 ]{};
		c.context->PSSetShaderResources( 0, 5, nulls );
		return true;
	}

	void on_level_shutdown( )
	{
		g_gpu_wanted.store( false, std::memory_order_release );
		{
			const std::scoped_lock gpu_lock( g_gpu_mutex );
			g_gpu = {};
		}
		const std::scoped_lock lock( g_mutex );
		retire_all( );
		g_manager = 0;
		g_map_loaded = false;
		g_engine_map.clear( );
		g_next_map_probe = {};
	}

	status get_status( )
	{
		status s{};
		s.map_lights = g_st_map_lights.load( std::memory_order_relaxed );
		s.fixtures = g_st_fixtures.load( std::memory_order_relaxed );
		s.active = g_st_active.load( std::memory_order_relaxed );
		s.budget = g_st_budget.load( std::memory_order_relaxed );
		s.night = g_st_night.load( std::memory_order_relaxed );
		return s;
	}

} // namespace features::world::night_lights
