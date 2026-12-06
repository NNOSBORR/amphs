#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "../deep_snow.hpp"
#include "../weather_types.hpp"

#include "postfx/postfx_vs_deep_snow.inc"
#include "postfx/postfx_ps_deep_snow.inc"

// Visao geral em ../deep_snow.hpp.
//
// Grade global: amostra (gx, gy) no centro da celula de 8 u, x = (gx + .5) * 8.
// Tile (tx, ty) = amostras [tx*64, tx*64+64) x [ty*64, ty*64+64) = 512 u.
//
// Jogo (stage 7):
//   1. tiles dentro do raio da camera entram na fila (mais perto primeiro);
//   2. trace vertical por amostra (primeiro hit de cima; vivo = pula e retraca)
//      -> altura + normal.z. Sem hit = buraco/fora do mapa;
//   3. tile com os 8 vizinhos prontos (ou fora do raio) monta a malha: regiao
//      3x3 tiles, espessura por amostra, fechamento + suavizacao, e por amostra
//      um quadrado (centro + 4 cantos) com cantos medios entre vizinhos
//      conectados (|dS| < 12 u). Lado quebrado: em cima da quina = beirada
//      arredondada que passa um pouco da face (posicao da face por trace
//      horizontal, cacheado); embaixo = estende ate a parede; sem parede =
//      saia que desce ate o chao.
//   4. malha pronta vai pra fila do render (mutex curto).
// Render (draw): sobe ate 24 malhas por frame (buffers IMUTAVEIS), corta por
// frustum, desenha tudo com um par VS/PS.
//
// Nada aqui usa thread_local nem excecao; traces so na thread do jogo.

namespace features::world::deep_snow {

	namespace {

		using clock = std::chrono::steady_clock;

		constexpr float k_cell = 8.0f;
		constexpr int k_n = 64;                              // amostras por lado do tile
		constexpr float k_tile = k_cell * k_n;               // 512 u
		constexpr int k_rn = k_n * 3;                        // regiao 3x3 tiles
		constexpr int k_cn = k_rn / 4;                       // grade grossa (32 u) da regiao
		constexpr int k_pad = 10;                            // amostras alem do tile processadas
		constexpr int k_max_tiles = 720;
		constexpr float k_conn = 12.0f;                      // degrau maximo (u) entre amostras ligadas
		constexpr std::uintptr_t k_mask = 0x1c3003;          // mesma mascara do "ao ar livre"
		constexpr std::uint8_t k_edge_unknown = 255;
		constexpr std::uint8_t k_edge_none = 254;
		constexpr float k_nan = std::numeric_limits<float>::quiet_NaN( );

		struct vertex
		{
			float x, y, z;
			std::int8_t nx, ny, nz, nw;
			std::uint8_t ao, thick, lip, seed;
		};
		static_assert( sizeof( vertex ) == 20 );

		struct params
		{
			float depth{}, ground{}, drifts{}, softness{}, distance{};
		};

		struct tile
		{
			int tx{}, ty{};
			int traced{};                        // amostras tracadas (0..4096)
			bool done{};
			bool any{};                          // algum hit
			std::vector<float> h, nz;            // 4096 cada (NaN = sem hit)
			std::vector<std::uint8_t> edge_top;  // 4096 * 4: face da quina vista de fora
			std::vector<std::uint8_t> edge_low;  // 4096 * 4: parede vista de baixo
			std::uint64_t built_key{};           // params com que foi montada (0 = nunca)
			unsigned built_mask{};               // vizinhos prontos naquela montagem
			bool published{};
			float dist{};
		};

		struct mesh_cpu
		{
			std::uint64_t key{};
			std::vector<vertex> v;
			std::vector<std::uint32_t> i;
			float lo[ 3 ]{}, hi[ 3 ]{};
		};

		// ── thread do jogo ──
		std::unordered_map<std::uint64_t, std::unique_ptr<tile>> g_tiles;
		params g_params{};
		params g_pending{};
		std::uint64_t g_param_key{ 1 };
		clock::time_point g_pending_since{};
		bool g_pending_valid{};
		bool g_was_enabled{};
		clock::time_point g_enabled_at{};
		clock::time_point g_next_log{};
		unsigned g_sec_traces{}, g_sec_edge{}, g_sec_builds{}, g_sec_hits{}, g_sec_alive{};
		unsigned g_sec_invisible{}, g_sec_los_hits{};   // hits sem BlockLOS / achados de novo so contra visivel
		double g_sec_trace_ms{}, g_sec_build_ms{};
		std::array<std::pair<std::uint32_t, unsigned>, 16> g_contents{};   // diagnostico: contents dos hits
		bool g_contents_logged{};

		// ── fila jogo -> render ──
		std::mutex g_mtx;
		std::vector<std::shared_ptr<mesh_cpu>> g_uploads;
		std::vector<std::uint64_t> g_removes;
		bool g_clear_all{};
		struct sky_block { int tx, ty; std::shared_ptr<std::vector<float>> h; };
		std::vector<sky_block> g_sky_blocks;           // sob g_mtx
		bool g_sky_reset{ true };                      // sob g_mtx: textura inteira volta a "desconhecido"
		std::atomic<bool> g_sky_wanted{};
		std::atomic<bool> g_sky_republish{};           // render -> jogo: textura nova, reenviar tiles tracados

		constexpr int k_sky_n = 2048;                  // texels por lado (8 u => 16384 u, wrap; distancia <= 7680)

		// ── mapa de teto (render) ──
		ID3D11Texture2D* g_sky_tex{};
		ID3D11ShaderResourceView* g_sky_srv{};
		ID3D11Device* g_sky_device{};

		// ── render ──
		struct gpu_tile
		{
			ID3D11Buffer* vb{};
			ID3D11Buffer* ib{};
			UINT count{};
			UINT bytes{};
			DXGI_FORMAT index_format{ DXGI_FORMAT_R32_UINT };
			float lo[ 3 ]{}, hi[ 3 ]{};
		};
		std::unordered_map<std::uint64_t, gpu_tile> g_gpu;
		std::vector<std::shared_ptr<mesh_cpu>> g_upload_backlog;
		ID3D11Device* g_device{};                // identidade
		ID3D11VertexShader* g_vs{};
		ID3D11PixelShader* g_ps{};
		ID3D11InputLayout* g_il{};
		ID3D11Buffer* g_cb{};
		ID3D11BlendState* g_blend{};
		ID3D11DepthStencilState* g_ds[ 2 ]{};    // [reversed]
		ID3D11RasterizerState* g_rs{};
		bool g_gpu_failed{};
		std::atomic<std::uint64_t> g_gpu_bytes{};

		template<class T>
		void safe_release( T*& p )
		{
			if ( p ) { p->Release( ); p = nullptr; }
		}

		[[nodiscard]] std::uint64_t tile_key( int tx, int ty )
		{
			return ( static_cast< std::uint64_t >( static_cast< std::uint32_t >( tx ) ) << 32 ) | static_cast< std::uint32_t >( ty );
		}

		[[nodiscard]] float clampf( float v, float lo, float hi, float fallback )
		{
			return std::isfinite( v ) ? std::clamp( v, lo, hi ) : fallback;
		}

		[[nodiscard]] float smooth( float e0, float e1, float x )
		{
			const float t = std::clamp( ( x - e0 ) / ( e1 - e0 ), 0.0f, 1.0f );
			return t * t * ( 3.0f - 2.0f * t );
		}

		[[nodiscard]] float hash2( int x, int y )
		{
			std::uint32_t h = static_cast< std::uint32_t >( x ) * 374761393u + static_cast< std::uint32_t >( y ) * 668265263u;
			h = ( h ^ ( h >> 13 ) ) * 1274126177u;
			h ^= h >> 16;
			return static_cast< float >( h & 0xFFFFFF ) / 16777215.0f;
		}

		// Ruido de valor no mundo (0..1), celula `scale` u.
		[[nodiscard]] float vnoise( float x, float y, float scale )
		{
			const float fx = x / scale, fy = y / scale;
			const float ix = std::floor( fx ), iy = std::floor( fy );
			const float ux = fx - ix, uy = fy - iy;
			const float sx = ux * ux * ( 3.0f - 2.0f * ux ), sy = uy * uy * ( 3.0f - 2.0f * uy );
			const int xi = static_cast< int >( ix ), yi = static_cast< int >( iy );
			const float a = hash2( xi, yi ), b = hash2( xi + 1, yi ), c = hash2( xi, yi + 1 ), d = hash2( xi + 1, yi + 1 );
			return ( a + ( b - a ) * sx ) + ( ( c + ( d - c ) * sx ) - ( a + ( b - a ) * sx ) ) * sy;
		}

		[[nodiscard]] params read_params( )
		{
			const auto& w = settings::g_world.m_weather;
			params p{};
			p.depth = clampf( w.deep_snow_depth.value, 0.5f, 32.0f, 8.0f );
			p.ground = clampf( w.deep_snow_ground.value, 0.0f, 8.0f, 2.0f );
			p.drifts = clampf( w.deep_snow_drifts.value, 0.0f, 1.0f, 0.6f );
			p.softness = clampf( w.deep_snow_softness.value, 0.0f, 1.0f, 0.6f );
			p.distance = clampf( w.deep_snow_distance.value, 1024.0f, 7680.0f, 3072.0f );
			return p;
		}

		[[nodiscard]] bool same_shape( const params& a, const params& b )
		{
			const auto eq = [ ]( float x, float y, float tol ) { return std::fabs( x - y ) <= tol; };
			return eq( a.depth, b.depth, 0.05f ) && eq( a.ground, b.ground, 0.05f ) && eq( a.drifts, b.drifts, 0.01f ) && eq( a.softness, b.softness, 0.01f );
		}

		void note_contents( std::uint32_t c )
		{
			for ( auto& [ value, count ] : g_contents )
			{
				if ( count && value == c ) { ++count; return; }
				if ( !count ) { value = c; count = 1; return; }
			}
		}

		// ── traces (thread do jogo) ──

		// Camada BlockLOS (bit 6): geometria que bloqueia a visao = visivel.
		// Mundo normal vem 0x400004c1 (solid|blocklos|blocklight|blocksound|
		// staticlevel). Clip invisivel das caixas/rampas da Mirage NAO tem
		// BlockLOS: neve pousava nele = placa cinza flutuando, "transparente"
		// (prints 10-11 no A e na sacada do palacio).
		constexpr std::uint32_t k_block_los = 0x40;

		struct tracer
		{
			std::uintptr_t pawn{};
			systems::tracing::filter filter{};
			systems::tracing::filter los{};      // so geometria que bloqueia visao
			bool ok{};

			void init( std::uintptr_t local_pawn )
			{
				pawn = local_pawn;
				filter = systems::g_tracing.make_filter( pawn, k_mask, 4 );
				los = systems::g_tracing.make_filter( pawn, k_block_los, 4 );
				ok = filter.vtable != 0;
			}

			[[nodiscard]] static bool visible( const systems::tracing::result& r )
			{
				return ( r.contents & k_block_los ) != 0;
			}

			[[nodiscard]] static bool alive( std::uintptr_t entity )
			{
				if ( !entity ) return false;
				const auto hp = memory::safe_read<int>( entity + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) );
				return hp && *hp > 0;
			}

			// Primeiro hit de cima. false = sem hit.
			bool column( float x, float y, float z_top, float z_bottom, float& h, float& nz )
			{
				math::vector3 start{ x, y, z_top };
				const math::vector3 end{ x, y, z_bottom };
				auto r = systems::g_tracing.trace( start, end, filter );
				++g_sec_traces;
				if ( std::isfinite( r.fraction ) && r.fraction <= 1e-4f )
				{
					// Comecou dentro de algo (teto/morro muito alto): tenta mais baixo.
					start.z = z_top - ( z_top - z_bottom ) * 0.35f;
					r = systems::g_tracing.trace( start, end, filter );
					++g_sec_traces;
					if ( std::isfinite( r.fraction ) && r.fraction <= 1e-4f ) return false;
				}
				if ( !std::isfinite( r.fraction ) || r.fraction >= 0.9999f ) return false;
				if ( alive( r.hit_entity ) )
				{
					// Jogador/galinha andando por cima: retraca ignorando ele.
					++g_sec_alive;
					const auto f = systems::g_tracing.make_filter( r.hit_entity, k_mask, 4 );
					r = systems::g_tracing.trace( start, end, f );
					++g_sec_traces;
					if ( !std::isfinite( r.fraction ) || r.fraction >= 0.9999f || r.fraction <= 1e-4f || alive( r.hit_entity ) ) return false;
				}
				if ( !visible( r ) )
				{
					// Clip invisivel / prop dinamico / escada: retraca so contra o que
					// bloqueia visao. Nada visivel embaixo = sem neve (e ceu aberto).
					++g_sec_invisible;
					if ( !g_contents_logged ) note_contents( r.contents );
					if ( !los.vtable ) return false;
					r = systems::g_tracing.trace( start, end, los );
					++g_sec_traces;
					if ( !std::isfinite( r.fraction ) || r.fraction >= 0.9999f || r.fraction <= 1e-4f || !visible( r ) || alive( r.hit_entity ) ) return false;
					++g_sec_los_hits;
				}
				h = r.end_pos.z;
				nz = r.normal.z;
				if ( !std::isfinite( h ) || !std::isfinite( nz ) ) return false;
				++g_sec_hits;
				if ( !g_contents_logged ) note_contents( r.contents );
				return true;
			}

			// Horizontal: distancia ate o hit (u), < 0 = nada / comecou dentro.
			float ray( const math::vector3& a, const math::vector3& b )
			{
				auto r = systems::g_tracing.trace( a, b, filter );
				++g_sec_edge;
				if ( std::isfinite( r.fraction ) && r.fraction < 0.9999f && r.fraction > 1e-3f && !visible( r ) && los.vtable )
				{
					// Face de clip invisivel na frente da face de verdade.
					r = systems::g_tracing.trace( a, b, los );
					++g_sec_edge;
					if ( std::isfinite( r.fraction ) && r.fraction < 0.9999f && !visible( r ) ) return -1.0f;
				}
				if ( !std::isfinite( r.fraction ) || r.fraction >= 0.9999f || r.fraction <= 1e-3f ) return -1.0f;
				return r.fraction * k_cell;
			}
		};

		// ── geracao ──

		[[nodiscard]] tile* find_tile( int tx, int ty )
		{
			const auto it = g_tiles.find( tile_key( tx, ty ) );
			return it == g_tiles.end( ) ? nullptr : it->second.get( );
		}

		[[nodiscard]] float tile_dist( int tx, int ty, float ex, float ey )
		{
			const float cx = ( static_cast< float >( tx ) + 0.5f ) * k_tile, cy = ( static_cast< float >( ty ) + 0.5f ) * k_tile;
			return std::sqrt( ( cx - ex ) * ( cx - ex ) + ( cy - ey ) * ( cy - ey ) );
		}

		[[nodiscard]] bool desired( int tx, int ty, float ex, float ey, float radius )
		{
			return tile_dist( tx, ty, ex, ey ) <= radius + k_tile * 0.71f;
		}

		// Traca amostras do tile ate acabar o orcamento. true = terminou.
		bool trace_tile( tile& t, tracer& tr, float eye_z, clock::time_point deadline )
		{
			if ( t.h.empty( ) )
			{
				t.h.assign( k_n * k_n, k_nan );
				t.nz.assign( k_n * k_n, 0.0f );
				t.edge_top.assign( k_n * k_n * 4, k_edge_unknown );
				t.edge_low.assign( k_n * k_n * 4, k_edge_unknown );
			}
			const float z_top = eye_z + 2600.0f, z_bottom = eye_z - 3600.0f;
			while ( t.traced < k_n * k_n )
			{
				if ( ( t.traced & 15 ) == 0 && clock::now( ) >= deadline ) return false;
				const int i = t.traced % k_n, j = t.traced / k_n;
				const float x = ( static_cast< float >( t.tx * k_n + i ) + 0.5f ) * k_cell;
				const float y = ( static_cast< float >( t.ty * k_n + j ) + 0.5f ) * k_cell;
				float h{}, nz{};
				if ( tr.column( x, y, z_top, z_bottom, h, nz ) )
				{
					t.h[ t.traced ] = h;
					t.nz[ t.traced ] = nz;
					t.any = true;
				}
				++t.traced;
			}
			t.done = true;
			return true;
		}

		// Regiao 3x3 tiles + campos derivados (buffers estaticos: so a thread do jogo).
		struct region
		{
			std::vector<float> H, NZ, S, D0, AO, C, M1, M2, tmp;
			std::vector<std::uint8_t> snow;     // amostra com neve

			void ensure( )
			{
				if ( H.size( ) == static_cast< std::size_t >( k_rn * k_rn ) ) return;
				H.assign( k_rn * k_rn, k_nan );
				NZ.assign( k_rn * k_rn, 0.0f );
				S.assign( k_rn * k_rn, k_nan );
				D0.assign( k_rn * k_rn, 0.0f );
				AO.assign( k_rn * k_rn, 1.0f );
				tmp.assign( k_rn * k_rn, k_nan );
				snow.assign( k_rn * k_rn, 0 );
				C.assign( k_cn * k_cn, k_nan );
				M1.assign( k_cn * k_cn, k_nan );
				M2.assign( k_cn * k_cn, k_nan );
			}
		};
		region g_rg;

		[[nodiscard]] inline int at( int x, int y ) { return y * k_rn + x; }

		// Minimo numa janela quadrada da grade grossa (NaN ignorado).
		void coarse_min( const std::vector<float>& in, std::vector<float>& out, int r )
		{
			std::vector<float>& row = g_rg.tmp;   // k_cn*k_cn cabe
			for ( int y = 0; y < k_cn; ++y )
				for ( int x = 0; x < k_cn; ++x )
				{
					float m = k_nan;
					for ( int k = std::max( 0, x - r ); k <= std::min( k_cn - 1, x + r ); ++k )
					{
						const float v = in[ y * k_cn + k ];
						if ( std::isfinite( v ) && !( v >= m ) ) m = v;
					}
					row[ y * k_cn + x ] = m;
				}
			for ( int y = 0; y < k_cn; ++y )
				for ( int x = 0; x < k_cn; ++x )
				{
					float m = k_nan;
					for ( int k = std::max( 0, y - r ); k <= std::min( k_cn - 1, y + r ); ++k )
					{
						const float v = row[ k * k_cn + x ];
						if ( std::isfinite( v ) && !( v >= m ) ) m = v;
					}
					out[ y * k_cn + x ] = m;
				}
		}

		// Campo de altura da neve na regiao. Processa [k_n - k_pad, 2k_n + k_pad).
		void shape_snow( const tile& t, const params& p )
		{
			auto& R = g_rg;
			const int lo = k_n - k_pad, hi = 2 * k_n + k_pad;
			const int ox = ( t.tx - 1 ) * k_n, oy = ( t.ty - 1 ) * k_n;   // amostra global da origem da regiao

			// Grade grossa: menor altura de cada bloco 4x4 -> minimo em 160 u e 512 u.
			for ( int cy = 0; cy < k_cn; ++cy )
				for ( int cx = 0; cx < k_cn; ++cx )
				{
					float m = k_nan;
					for ( int y = cy * 4; y < cy * 4 + 4; ++y )
						for ( int x = cx * 4; x < cx * 4 + 4; ++x )
						{
							const float v = R.H[ at( x, y ) ];
							if ( std::isfinite( v ) && !( v >= m ) ) m = v;
						}
					R.C[ cy * k_cn + cx ] = m;
				}
			coarse_min( R.C, R.M1, 5 );
			coarse_min( R.C, R.M2, 16 );

			// Espessura por amostra.
			for ( int y = lo; y < hi; ++y )
				for ( int x = lo; x < hi; ++x )
				{
					const int s = at( x, y );
					R.S[ s ] = k_nan;
					R.D0[ s ] = 0.0f;
					R.snow[ s ] = 0;
					const float h = R.H[ s ];
					if ( !std::isfinite( h ) ) continue;
					const float slope = smooth( 0.45f, 0.8f, R.NZ[ s ] );
					if ( slope <= 0.0f ) continue;
					const int c = ( y / 4 ) * k_cn + x / 4;
					const float m1 = std::isfinite( R.M1[ c ] ) ? R.M1[ c ] : h;
					const float m2 = std::isfinite( R.M2[ c ] ) ? R.M2[ c ] : h;
					// "Pilha": topo de coisa (carro, muro, caixa, telhado) acima do chao em volta.
					const float pile = std::max( smooth( 6.0f, 18.0f, h - m1 ), smooth( 80.0f, 150.0f, h - m2 ) );
					const float wx = ( static_cast< float >( ox + x ) + 0.5f ) * k_cell;
					const float wy = ( static_cast< float >( oy + y ) + 0.5f ) * k_cell;
					const float n1 = vnoise( wx, wy, 96.0f );
					float d = ( p.ground + ( p.depth - p.ground ) * pile ) * slope * ( 0.75f + 0.5f * n1 );
					// Monte no pe da parede (chao andavel perto de algo >= 20 u mais alto).
					if ( p.drifts > 0.0f && pile < 0.6f )
					{
						float best = 99.0f;
						for ( int dy = -3; dy <= 3; ++dy )
							for ( int dx = -3; dx <= 3; ++dx )
							{
								const int nx = x + dx, ny = y + dy;
								if ( nx < 0 || ny < 0 || nx >= k_rn || ny >= k_rn ) continue;
								const float hn = R.H[ at( nx, ny ) ];
								if ( std::isfinite( hn ) && hn > h + 20.0f )
									best = std::min( best, std::sqrt( static_cast< float >( dx * dx + dy * dy ) ) );
							}
						if ( best < 3.6f )
						{
							const float w = std::clamp( 1.0f - ( best - 1.0f ) / 2.6f, 0.0f, 1.0f );
							const float n2 = vnoise( wx + 311.0f, wy - 97.0f, 40.0f );
							d += p.depth * p.drifts * 0.85f * w * w * ( 0.55f + 0.45f * n2 ) * slope;
						}
					}
					// Chao andavel com teto (10-11: sacada do palacio virou paredao na
					// altura do olho = chao + monte da parede + fecha-fresta somados).
					if ( pile < 0.5f ) d = std::min( d, p.ground * 1.25f + p.depth * 0.5f * p.drifts );
					if ( d < 0.12f ) continue;
					R.D0[ s ] = d;
					R.S[ s ] = h + d;
					R.snow[ s ] = pile >= 0.5f ? 2 : 1;   // 2 = em cima de objeto (recebe fecha-fresta)
				}

			// Fechamento (max depois min) preenche frestas/vaos estreitos: carro
			// vira um monte, vao de janela/entre caixas enche. Limitado.
			const int rc = p.softness > 0.66f ? 2 : p.softness > 0.2f ? 1 : 0;
			const float fill_max = p.depth * ( 0.25f + 0.6f * p.softness );
			if ( rc > 0 )
			{
				for ( int y = lo; y < hi; ++y )
					for ( int x = lo; x < hi; ++x )
					{
						float m = k_nan;
						for ( int dy = -rc; dy <= rc; ++dy )
							for ( int dx = -rc; dx <= rc; ++dx )
							{
								const int nx = std::clamp( x + dx, lo, hi - 1 ), ny = std::clamp( y + dy, lo, hi - 1 );
								const float v = R.S[ at( nx, ny ) ];
								if ( std::isfinite( v ) && !( v <= m ) ) m = v;
							}
						R.tmp[ at( x, y ) ] = m;
					}
				for ( int y = lo; y < hi; ++y )
					for ( int x = lo; x < hi; ++x )
					{
						const int s = at( x, y );
						if ( R.snow[ s ] != 2 ) continue;   // so em cima de objeto (vao de carro/caixa), nunca chao
						float m = k_nan;
						for ( int dy = -rc; dy <= rc; ++dy )
							for ( int dx = -rc; dx <= rc; ++dx )
							{
								const int nx = std::clamp( x + dx, lo, hi - 1 ), ny = std::clamp( y + dy, lo, hi - 1 );
								const int q = at( nx, ny );
								if ( !R.snow[ q ] ) continue;
								const float v = R.tmp[ q ];
								if ( std::isfinite( v ) && !( v >= m ) ) m = v;
							}
						if ( std::isfinite( m ) ) R.S[ s ] = std::clamp( m, R.S[ s ], R.S[ s ] + fill_max );
					}
			}

			// Suavizacao entre amostras ligadas: montes arredondados.
			const int iters = 1 + static_cast< int >( p.softness * 2.5f );
			for ( int it = 0; it < iters; ++it )
			{
				for ( int y = lo + 1; y < hi - 1; ++y )
					for ( int x = lo + 1; x < hi - 1; ++x )
					{
						const int s = at( x, y );
						if ( !R.snow[ s ] ) { R.tmp[ s ] = k_nan; continue; }
						const float sv = R.S[ s ];
						float sum = sv * 2.0f, wsum = 2.0f;
						for ( int dy = -1; dy <= 1; ++dy )
							for ( int dx = -1; dx <= 1; ++dx )
							{
								if ( !dx && !dy ) continue;
								const int q = at( x + dx, y + dy );
								if ( !R.snow[ q ] || std::fabs( R.S[ q ] - sv ) >= k_conn ) continue;
								const float w = ( dx && dy ) ? 0.7f : 1.0f;
								sum += R.S[ q ] * w;
								wsum += w;
							}
						const float h = R.H[ s ], d0 = R.D0[ s ];
						// Chao: a suavizacao nao sobe acima da espessura dele (sem montanha
						// puxada do muro vizinho); objeto: ate o fecha-fresta.
						R.tmp[ s ] = std::clamp( sum / wsum, h + d0 * 0.45f, h + d0 + ( R.snow[ s ] == 2 ? fill_max : 0.0f ) );
					}
				for ( int y = lo + 1; y < hi - 1; ++y )
					for ( int x = lo + 1; x < hi - 1; ++x )
					{
						const int s = at( x, y );
						if ( R.snow[ s ] ) R.S[ s ] = R.tmp[ s ];
					}
			}

			// Domo nas capas (montinho fofo do video): em cima de objeto a neve
			// sobe ate +35% da espessura a 3 amostras (24 u) da borda da capa.
			// Distancia ate a borda por chanfro (2 passadas) so entre amostras ligadas.
			{
				auto& dist = R.tmp;
				const auto linked = [ & ]( int x, int y, int nx, int ny )
					{
						if ( nx < lo || ny < lo || nx >= hi || ny >= hi ) return false;
						const int a = at( x, y ), b = at( nx, ny );
						return R.snow[ a ] && R.snow[ b ] && std::fabs( R.S[ a ] - R.S[ b ] ) < k_conn;
					};
				const auto is_edge = [ & ]( int x, int y )
					{
						return !linked( x, y, x + 1, y ) || !linked( x, y, x - 1, y ) || !linked( x, y, x, y + 1 ) || !linked( x, y, x, y - 1 );
					};
				for ( int y = lo; y < hi; ++y )
					for ( int x = lo; x < hi; ++x )
					{
						const int s = at( x, y );
						dist[ s ] = R.snow[ s ] != 2 ? 0.0f : ( x == lo || y == lo || x == hi - 1 || y == hi - 1 || is_edge( x, y ) ) ? 0.0f : 99.0f;
					}
				for ( int y = lo + 1; y < hi; ++y )
					for ( int x = lo + 1; x < hi - 1; ++x )
					{
						const int s = at( x, y );
						if ( dist[ s ] <= 0.0f ) continue;
						dist[ s ] = std::min( { dist[ s ], dist[ at( x - 1, y ) ] + 1.0f, dist[ at( x, y - 1 ) ] + 1.0f,
												dist[ at( x - 1, y - 1 ) ] + 1.414f, dist[ at( x + 1, y - 1 ) ] + 1.414f } );
					}
				for ( int y = hi - 2; y >= lo; --y )
					for ( int x = hi - 2; x > lo; --x )
					{
						const int s = at( x, y );
						if ( dist[ s ] <= 0.0f ) continue;
						dist[ s ] = std::min( { dist[ s ], dist[ at( x + 1, y ) ] + 1.0f, dist[ at( x, y + 1 ) ] + 1.0f,
												dist[ at( x + 1, y + 1 ) ] + 1.414f, dist[ at( x - 1, y + 1 ) ] + 1.414f } );
					}
				const float dome = 0.35f * ( 0.4f + 0.6f * p.softness );
				for ( int y = lo; y < hi; ++y )
					for ( int x = lo; x < hi; ++x )
					{
						const int s = at( x, y );
						if ( R.snow[ s ] != 2 ) continue;
						const float t = std::clamp( dist[ s ] / 3.0f, 0.0f, 1.0f );
						const float k = t * t * ( 3.0f - 2.0f * t );
						R.S[ s ] += R.D0[ s ] * dome * ( 0.35f + 0.65f * k );
					}
			}

			// Oclusao: vala/cantinho (media dos ligados em 5x5 acima da amostra).
			for ( int y = lo + 2; y < hi - 2; ++y )
				for ( int x = lo + 2; x < hi - 2; ++x )
				{
					const int s = at( x, y );
					R.AO[ s ] = 1.0f;
					if ( !R.snow[ s ] ) continue;
					const float sv = R.S[ s ];
					float sum = 0.0f;
					int cnt = 0, walls = 0;
					for ( int dy = -2; dy <= 2; ++dy )
						for ( int dx = -2; dx <= 2; ++dx )
						{
							const int q = at( x + dx, y + dy );
							const float hq = R.H[ q ];
							if ( std::isfinite( hq ) && hq > sv + 24.0f ) ++walls;
							if ( !R.snow[ q ] || std::fabs( R.S[ q ] - sv ) >= k_conn ) continue;
							sum += R.S[ q ];
							++cnt;
						}
					const float cav = cnt ? sum / static_cast< float >( cnt ) - sv : 0.0f;
					// 10-11: parede pesava demais (faixa cinza-azulada no pe de toda parede).
					R.AO[ s ] = std::clamp( 1.0f - std::max( cav, 0.0f ) / 10.0f * 0.3f - static_cast< float >( walls ) * 0.008f, 0.7f, 1.0f );
				}
		}

		// Uma amostra da regiao tem neve? (fora da faixa processada = nao)
		[[nodiscard]] inline bool has_snow( int x, int y )
		{
			const int lo = k_n - k_pad, hi = 2 * k_n + k_pad;
			return x >= lo && y >= lo && x < hi && y < hi && g_rg.snow[ at( x, y ) ];
		}

		[[nodiscard]] inline bool connected( int ax, int ay, int bx, int by )
		{
			return has_snow( ax, ay ) && has_snow( bx, by ) && std::fabs( g_rg.S[ at( ax, ay ) ] - g_rg.S[ at( bx, by ) ] ) < k_conn;
		}

		enum class side_kind : std::uint8_t { shared, wall, skirt, lip };

		struct builder
		{
			std::vector<vertex> v;
			std::vector<std::uint32_t> idx;
			float lo[ 3 ]{ 1e30f, 1e30f, 1e30f }, hi[ 3 ]{ -1e30f, -1e30f, -1e30f };

			std::uint32_t add( float x, float y, float z, float nx, float ny, float nz, float ao, float thick, bool lip, std::uint8_t seed )
			{
				const float len = std::sqrt( nx * nx + ny * ny + nz * nz );
				if ( len > 1e-6f ) { nx /= len; ny /= len; nz /= len; } else { nx = ny = 0.0f; nz = 1.0f; }
				vertex o{};
				o.x = x; o.y = y; o.z = z;
				o.nx = static_cast< std::int8_t >( std::lround( nx * 127.0f ) );
				o.ny = static_cast< std::int8_t >( std::lround( ny * 127.0f ) );
				o.nz = static_cast< std::int8_t >( std::lround( nz * 127.0f ) );
				o.ao = static_cast< std::uint8_t >( std::lround( std::clamp( ao, 0.0f, 1.0f ) * 255.0f ) );
				o.thick = static_cast< std::uint8_t >( std::lround( std::clamp( thick / 32.0f, 0.0f, 1.0f ) * 255.0f ) );
				o.lip = lip ? 255 : 0;
				o.seed = seed;
				lo[ 0 ] = std::min( lo[ 0 ], x ); lo[ 1 ] = std::min( lo[ 1 ], y ); lo[ 2 ] = std::min( lo[ 2 ], z );
				hi[ 0 ] = std::max( hi[ 0 ], x ); hi[ 1 ] = std::max( hi[ 1 ], y ); hi[ 2 ] = std::max( hi[ 2 ], z );
				v.push_back( o );
				return static_cast< std::uint32_t >( v.size( ) - 1 );
			}

			void tri( std::uint32_t a, std::uint32_t b, std::uint32_t c ) { idx.push_back( a ); idx.push_back( b ); idx.push_back( c ); }
			void quad( std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d ) { tri( a, b, c ); tri( a, c, d ); }
		};

		// Perfil de beirada/saia: (pra fora, pra baixo, angulo da normal) por anel.
		struct ring { float out, down, phi; };

		void lip_profile( float o, float L, std::array<ring, 5>& r )
		{
			// Topo -> bulbo pra fora -> volta pra dentro da face (escondido).
			r[ 0 ] = { 0.0f, 0.0f, 1.30f };
			r[ 1 ] = { 0.40f * o, 0.20f * L, 0.55f };
			r[ 2 ] = { 0.50f * o, 0.48f * L, -0.05f };
			r[ 3 ] = { 0.15f * o, 0.78f * L, -0.80f };
			r[ 4 ] = { -o - 0.4f, L, -1.30f };
		}

		// Saia (fim da neve no mesmo nivel: sob marquise, sem neve ao lado):
		// rampa baixa que afina ate o chao, nao degrau de laje (print 10-11).
		void skirt_profile( float d, std::array<ring, 5>& r )
		{
			const float o = std::clamp( d * 3.0f, 2.0f, 12.0f );
			r[ 0 ] = { 0.0f, 0.0f, 1.45f };
			r[ 1 ] = { 0.30f * o, 0.18f * d, 1.30f };
			r[ 2 ] = { 0.60f * o, 0.55f * d, 1.20f };
			r[ 3 ] = { 0.85f * o, 0.85f * d, 1.30f };
			r[ 4 ] = { 1.00f * o, d + 0.6f, 1.45f };
		}

		// Monta a malha do tile. false = orcamento acabou nos traces de quina
		// (cache guarda o que ja foi feito; tenta de novo no proximo frame).
		bool build_tile( tile& t, const params& p, tracer& tr, clock::time_point deadline, std::shared_ptr<mesh_cpu>& out )
		{
			auto& R = g_rg;
			R.ensure( );
			// Regiao: 3x3 tiles (vizinho ausente = NaN).
			for ( int dy = -1; dy <= 1; ++dy )
				for ( int dx = -1; dx <= 1; ++dx )
				{
					const tile* n = find_tile( t.tx + dx, t.ty + dy );
					const bool ok = n && n->done && !n->h.empty( );
					for ( int j = 0; j < k_n; ++j )
					{
						const int ry = ( dy + 1 ) * k_n + j;
						for ( int i = 0; i < k_n; ++i )
						{
							const int rx = ( dx + 1 ) * k_n + i;
							R.H[ at( rx, ry ) ] = ok ? n->h[ j * k_n + i ] : k_nan;
							R.NZ[ at( rx, ry ) ] = ok ? n->nz[ j * k_n + i ] : 0.0f;
						}
					}
				}
			shape_snow( t, p );

			// 10-11: 0.45 dava ate ~9 u pra fora = "cano" cinza no topo do muro.
			const float overhang_k = 0.25f * ( 0.5f + p.softness );
			builder b{};
			b.v.reserve( 8192 );
			b.idx.reserve( 16384 );
			const int dirs[ 4 ][ 2 ]{ { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
			// Sempre deixa uns traces passarem: a montagem anda mesmo se o
			// orcamento ja tiver acabado (o cache guarda tudo entre tentativas).
			int forced = 96;
			const auto out_of_time = [ & ]( ) { return clock::now( ) >= deadline && --forced < 0; };

			for ( int j = 0; j < k_n; ++j )
				for ( int i = 0; i < k_n; ++i )
				{
					const int x = k_n + i, y = k_n + j;
					if ( !has_snow( x, y ) ) continue;
					const int s = at( x, y );
					const float S = R.S[ s ], h = R.H[ s ], D = std::max( S - h, 0.05f );
					const float wx = ( static_cast< float >( t.tx * k_n + i ) + 0.5f ) * k_cell;
					const float wy = ( static_cast< float >( t.ty * k_n + j ) + 0.5f ) * k_cell;
					const std::uint8_t seed = static_cast< std::uint8_t >( hash2( t.tx * k_n + i, t.ty * k_n + j ) * 255.0f );
					const float o = std::clamp( D * overhang_k, 0.5f, 3.5f );

					// Lados.
					side_kind kind[ 4 ]{};
					float ext[ 4 ]{};
					for ( int d = 0; d < 4; ++d )
					{
						const int nx = x + dirs[ d ][ 0 ], ny = y + dirs[ d ][ 1 ];
						if ( connected( x, y, nx, ny ) ) { kind[ d ] = side_kind::shared; ext[ d ] = k_cell * 0.5f; continue; }
						const bool n_snow = has_snow( nx, ny );
						const float hn = R.H[ at( nx, ny ) ];
						const std::size_t e = static_cast< std::size_t >( ( j * k_n + i ) * 4 + d );
						const float dxw = static_cast< float >( dirs[ d ][ 0 ] ), dyw = static_cast< float >( dirs[ d ][ 1 ] );
						// Vizinho mais alto (com neve acima da nossa, ou sem neve mas
						// degrau grande: rampa ingreme, parede de telhado) = somos o de baixo.
						const bool n_higher = n_snow ? R.S[ at( nx, ny ) ] > S : std::isfinite( hn ) && hn > h + k_conn;
						if ( n_higher )
						{
							// Somos o lado de baixo: ate a parede (trace do pe, rente ao chao).
							if ( t.edge_low[ e ] == k_edge_unknown )
							{
								if ( out_of_time( ) ) return false;
								const math::vector3 a{ wx, wy, h + 1.0f }, c{ wx + dxw * k_cell, wy + dyw * k_cell, h + 1.0f };
								const float dist = tr.ray( a, c );
								t.edge_low[ e ] = dist < 0.0f ? k_edge_none : static_cast< std::uint8_t >( std::clamp( dist * 32.0f, 0.0f, 250.0f ) );
							}
							if ( t.edge_low[ e ] == k_edge_none ) { kind[ d ] = side_kind::skirt; ext[ d ] = k_cell * 0.5f; }
							else { kind[ d ] = side_kind::wall; ext[ d ] = std::clamp( t.edge_low[ e ] / 32.0f + 0.6f, 1.0f, k_cell ); }
							continue;
						}
						// Somos o topo (vizinho mais baixo, sem neve ou buraco): acha a face da quina
						// com um trace de fora pra dentro logo abaixo do topo.
						if ( t.edge_top[ e ] == k_edge_unknown )
						{
							if ( out_of_time( ) ) return false;
							const math::vector3 a{ wx + dxw * k_cell, wy + dyw * k_cell, h - 1.5f }, c{ wx, wy, h - 1.5f };
							const float dist = tr.ray( a, c );
							t.edge_top[ e ] = dist < 0.0f ? k_edge_none : static_cast< std::uint8_t >( std::clamp( dist * 32.0f, 0.0f, 250.0f ) );
						}
						const bool similar_floor = !n_snow && std::isfinite( hn ) && std::fabs( hn - h ) < k_conn;
						if ( t.edge_top[ e ] != k_edge_none )
						{
							const float face = k_cell - t.edge_top[ e ] / 32.0f;   // distancia da amostra ate a face
							kind[ d ] = side_kind::lip;
							ext[ d ] = std::clamp( face, 0.5f, k_cell ) + o;
						}
						else if ( similar_floor )
						{
							kind[ d ] = side_kind::skirt;
							ext[ d ] = k_cell * 0.5f;
						}
						else
						{
							kind[ d ] = side_kind::lip;
							ext[ d ] = k_cell * 0.5f + o * 0.5f;
						}
					}

					// Gradiente da propria amostra (vizinhos ligados).
					const auto sval = [ & ]( int qx, int qy ) { return R.S[ at( qx, qy ) ]; };
					const float sxp = connected( x, y, x + 1, y ) ? sval( x + 1, y ) : S, sxm = connected( x, y, x - 1, y ) ? sval( x - 1, y ) : S;
					const float syp = connected( x, y, x, y + 1 ) ? sval( x, y + 1 ) : S, sym = connected( x, y, x, y - 1 ) ? sval( x, y - 1 ) : S;
					const float gxs = ( sxp - sxm ) / ( 2.0f * k_cell ), gys = ( syp - sym ) / ( 2.0f * k_cell );
					const float ao = R.AO[ s ];

					// Cantos: media do componente ligado da amostra no bloco 2x2.
					struct corner { std::uint32_t id; float px, py, pz; float nx, ny, nz; };
					corner cs[ 4 ]{};
					const int corner_sign[ 4 ][ 2 ]{ { 1, 1 }, { -1, 1 }, { -1, -1 }, { 1, -1 } };
					for ( int c = 0; c < 4; ++c )
					{
						const int sx = corner_sign[ c ][ 0 ], sy = corner_sign[ c ][ 1 ];
						const bool inx = connected( x, y, x + sx, y );
						const bool iny = connected( x, y, x, y + sy );
						const bool inxy = ( inx && connected( x + sx, y, x + sx, y + sy ) ) || ( iny && connected( x, y + sy, x + sx, y + sy ) );
						float sum = S, cnt = 1.0f, aos = ao;
						if ( inx ) { sum += sval( x + sx, y ); cnt += 1.0f; aos += R.AO[ at( x + sx, y ) ]; }
						if ( iny ) { sum += sval( x, y + sy ); cnt += 1.0f; aos += R.AO[ at( x, y + sy ) ]; }
						if ( inxy ) { sum += sval( x + sx, y + sy ); cnt += 1.0f; aos += R.AO[ at( x + sx, y + sy ) ]; }
						float gx = 0.0f, gy = 0.0f, ngx = 0.0f, ngy = 0.0f;
						if ( inx ) { gx += ( sval( x + sx, y ) - S ) * static_cast< float >( sx ); ngx += 1.0f; }
						if ( iny && inxy ) { gx += ( sval( x + sx, y + sy ) - sval( x, y + sy ) ) * static_cast< float >( sx ); ngx += 1.0f; }
						if ( iny ) { gy += ( sval( x, y + sy ) - S ) * static_cast< float >( sy ); ngy += 1.0f; }
						if ( inx && inxy ) { gy += ( sval( x + sx, y + sy ) - sval( x + sx, y ) ) * static_cast< float >( sy ); ngy += 1.0f; }
						const float cgx = ngx > 0.0f ? gx / ( ngx * k_cell ) : gxs;
						const float cgy = ngy > 0.0f ? gy / ( ngy * k_cell ) : gys;
						const int side_x = sx > 0 ? 0 : 1, side_y = sy > 0 ? 2 : 3;
						auto& k = cs[ c ];
						k.px = wx + static_cast< float >( sx ) * ext[ side_x ];
						k.py = wy + static_cast< float >( sy ) * ext[ side_y ];
						k.pz = sum / cnt;
						// Canto de beirada: a superficie ja comeca a rolar pra fora.
						float bx = 0.0f, by = 0.0f;
						if ( kind[ side_x ] == side_kind::lip || kind[ side_x ] == side_kind::skirt ) bx = static_cast< float >( sx ) * 0.35f;
						if ( kind[ side_y ] == side_kind::lip || kind[ side_y ] == side_kind::skirt ) by = static_cast< float >( sy ) * 0.35f;
						k.nx = -cgx + bx; k.ny = -cgy + by; k.nz = 1.0f;
						k.id = b.add( k.px, k.py, k.pz, k.nx, k.ny, k.nz, aos / cnt, D, false, seed );
					}
					// Quadrado plano no meio da neve (a maioria do chao): 2 triangulos
					// sem o vertice central (memoria da GPU, log 10-11: ~650 KB/tile).
					const bool all_shared = kind[ 0 ] == side_kind::shared && kind[ 1 ] == side_kind::shared
						&& kind[ 2 ] == side_kind::shared && kind[ 3 ] == side_kind::shared;
					const float mid = ( cs[ 0 ].pz + cs[ 1 ].pz + cs[ 2 ].pz + cs[ 3 ].pz ) * 0.25f;
					const float twist = std::fabs( ( cs[ 0 ].pz + cs[ 2 ].pz ) - ( cs[ 1 ].pz + cs[ 3 ].pz ) );
					if ( all_shared && std::fabs( S - mid ) < 0.25f && twist < 0.4f )
					{
						b.tri( cs[ 0 ].id, cs[ 1 ].id, cs[ 2 ].id );
						b.tri( cs[ 0 ].id, cs[ 2 ].id, cs[ 3 ].id );
					}
					else
					{
						const std::uint32_t center = b.add( wx, wy, S, -gxs, -gys, 1.0f, ao, D, false, seed );
						for ( int c = 0; c < 4; ++c ) b.tri( center, cs[ c ].id, cs[ ( c + 1 ) % 4 ].id );
					}

					// Beiradas/saias por lado: lado d liga os cantos (c0, c1).
					const int side_corners[ 4 ][ 2 ]{ { 3, 0 }, { 1, 2 }, { 0, 1 }, { 2, 3 } };
					// Beirada desce a espessura toda + o bulbo (passa um pouco da quina).
					const float L_lip = std::max( 1.0f, D * 0.8f + o ) * ( 0.8f + 0.4f * ( static_cast< float >( seed ) / 255.0f ) );
					for ( int d = 0; d < 4; ++d )
					{
						if ( kind[ d ] != side_kind::lip && kind[ d ] != side_kind::skirt ) continue;
						std::array<ring, 5> pr{};
						const bool lip = kind[ d ] == side_kind::lip;
						if ( lip ) lip_profile( o, L_lip, pr ); else skirt_profile( D, pr );
						const float ux = static_cast< float >( dirs[ d ][ 0 ] ), uy = static_cast< float >( dirs[ d ][ 1 ] );
						const auto& c0 = cs[ side_corners[ d ][ 0 ] ];
						const auto& c1 = cs[ side_corners[ d ][ 1 ] ];
						std::uint32_t prev0 = 0, prev1 = 0;
						for ( int r = 0; r < 5; ++r )
						{
							const float cphi = std::cos( pr[ r ].phi ), sphi = std::sin( pr[ r ].phi );
							const float rao = ao * ( lip ? 0.92f : 0.97f );
							const auto i0 = b.add( c0.px + ux * pr[ r ].out, c0.py + uy * pr[ r ].out, c0.pz - pr[ r ].down, ux * cphi, uy * cphi, sphi, rao, D, true, seed );
							const auto i1 = b.add( c1.px + ux * pr[ r ].out, c1.py + uy * pr[ r ].out, c1.pz - pr[ r ].down, ux * cphi, uy * cphi, sphi, rao, D, true, seed );
							if ( r > 0 ) b.quad( prev0, prev1, i1, i0 );
							prev0 = i0; prev1 = i1;
						}
					}

					// Quina externa (dois lados com beirada): beirada girada em volta do canto.
					const int corner_sides[ 4 ][ 2 ]{ { 0, 2 }, { 1, 2 }, { 1, 3 }, { 0, 3 } };
					for ( int c = 0; c < 4; ++c )
					{
						const int da = corner_sides[ c ][ 0 ], db = corner_sides[ c ][ 1 ];
						if ( kind[ da ] != side_kind::lip || kind[ db ] != side_kind::lip ) continue;
						std::array<ring, 5> pr{};
						lip_profile( o, L_lip, pr );
						const auto& q = cs[ c ];
						constexpr int k_steps = 4;
						std::uint32_t prev[ 5 ]{};
						for ( int a = 0; a <= k_steps; ++a )
						{
							const float th = static_cast< float >( a ) / k_steps * 1.5707963f;
							const float ux = std::cos( th ) * static_cast< float >( dirs[ da ][ 0 ] ) + std::sin( th ) * static_cast< float >( dirs[ db ][ 0 ] );
							const float uy = std::cos( th ) * static_cast< float >( dirs[ da ][ 1 ] ) + std::sin( th ) * static_cast< float >( dirs[ db ][ 1 ] );
							std::uint32_t cur[ 5 ]{};
							for ( int r = 0; r < 5; ++r )
							{
								const float cphi = std::cos( pr[ r ].phi ), sphi = std::sin( pr[ r ].phi );
								cur[ r ] = b.add( q.px + ux * pr[ r ].out, q.py + uy * pr[ r ].out, q.pz - pr[ r ].down, ux * cphi, uy * cphi, sphi, ao * 0.92f, D, true, seed );
								if ( a > 0 && r > 0 ) b.quad( prev[ r - 1 ], cur[ r - 1 ], cur[ r ], prev[ r ] );
							}
							std::memcpy( prev, cur, sizeof( prev ) );
						}
					}
				}

			auto m = std::make_shared<mesh_cpu>( );
			m->key = tile_key( t.tx, t.ty );
			m->v = std::move( b.v );
			m->i = std::move( b.idx );
			std::memcpy( m->lo, b.lo, sizeof( b.lo ) );
			std::memcpy( m->hi, b.hi, sizeof( b.hi ) );
			out = std::move( m );
			return true;
		}

		[[nodiscard]] unsigned neighbor_mask( const tile& t )
		{
			unsigned mask = 0, bit = 0;
			for ( int dy = -1; dy <= 1; ++dy )
				for ( int dx = -1; dx <= 1; ++dx )
				{
					if ( !dx && !dy ) continue;
					const tile* n = find_tile( t.tx + dx, t.ty + dy );
					if ( n && n->done ) mask |= 1u << bit;
					++bit;
				}
			return mask;
		}

		void publish_mesh( std::shared_ptr<mesh_cpu> m )
		{
			std::scoped_lock lock( g_mtx );
			g_uploads.push_back( std::move( m ) );
		}

		void publish_remove( std::uint64_t key )
		{
			std::scoped_lock lock( g_mtx );
			g_removes.push_back( key );
		}

		// Bloco 64x64 do mapa de teto: alturas do tile (tracado) ou "desconhecido"
		// (tile novo: o slot do wrap pode ter dado de outro lugar a 8192 u).
		void publish_sky( const tile& t, bool traced )
		{
			auto h = std::make_shared<std::vector<float>>( k_n * k_n, k_sky_unknown );
			if ( traced && t.h.size( ) == static_cast< std::size_t >( k_n * k_n ) )
				for ( int k = 0; k < k_n * k_n; ++k )
					( *h )[ k ] = std::isfinite( t.h[ k ] ) ? t.h[ k ] : k_sky_open;
			std::scoped_lock lock( g_mtx );
			std::erase_if( g_sky_blocks, [ &t ]( const sky_block& b ) { return b.tx == t.tx && b.ty == t.ty; } );
			g_sky_blocks.push_back( { t.tx, t.ty, std::move( h ) } );
		}

		void clear_everything( )
		{
			g_tiles.clear( );
			g_contents = {};
			g_contents_logged = false;
			std::scoped_lock lock( g_mtx );
			g_uploads.clear( );
			g_removes.clear( );
			g_clear_all = true;
			g_sky_blocks.clear( );
			g_sky_reset = true;
		}

		void log_second( )
		{
			const auto now = clock::now( );
			if ( now < g_next_log ) return;
			g_next_log = now + std::chrono::seconds( 2 );
			if ( !g_sec_traces && !g_sec_builds ) return;
			unsigned done = 0, meshed = 0;
			for ( const auto& [ k, t ] : g_tiles ) { done += t->done; meshed += t->published; }
			diag::writef( diag::level::info, "[deep snow] tiles %u (traced %u, meshed %u) | 2s: traces %u (%.1f ms, hits %u, alive %u, invisible %u -> visible below %u) edge %u | builds %u (%.1f ms) | gpu %.1f MB",
						  static_cast< unsigned >( g_tiles.size( ) ), done, meshed, g_sec_traces, g_sec_trace_ms, g_sec_hits, g_sec_alive, g_sec_invisible, g_sec_los_hits, g_sec_edge,
						  g_sec_builds, g_sec_build_ms, static_cast< double >( g_gpu_bytes.load( std::memory_order_relaxed ) ) / ( 1024.0 * 1024.0 ) );
			g_sec_traces = g_sec_edge = g_sec_builds = g_sec_hits = g_sec_alive = 0;
			g_sec_invisible = g_sec_los_hits = 0;
			g_sec_trace_ms = g_sec_build_ms = 0.0;
			if ( !g_contents_logged && done >= 16 )
			{
				g_contents_logged = true;
				char line[ 512 ]{};
				int len = 0;
				for ( const auto& [ value, count ] : g_contents )
					if ( count && len < 480 ) len += _snprintf_s( line + len, sizeof( line ) - len, _TRUNCATE, " 0x%x:%u", value, count );
				diag::writef( diag::level::info, "[deep snow] hit contents:%s", line );
			}
		}

	} // namespace

	bool enabled( )
	{
		return settings::g_world.m_weather.deep_snow.value;
	}

	void on_frame_stage( )
	{
		// Traces rodam com a neve funda OU com o object snow (mapa de teto);
		// malha so com a neve funda.
		const bool mesh_on = enabled( );
		if ( !mesh_on && !g_sky_wanted.load( std::memory_order_relaxed ) )
		{
			if ( g_was_enabled ) { clear_everything( ); g_was_enabled = false; }
			return;
		}
		if ( !mesh_on )
		{
			for ( auto& [ k, t ] : g_tiles )
				if ( t->published ) { publish_remove( k ); t->published = false; t->built_key = 0; }
		}
		const auto now = clock::now( );
		if ( !g_was_enabled )
		{
			g_was_enabled = true;
			g_enabled_at = now;
			g_params = read_params( );
			++g_param_key;
			diag::writef( diag::level::info, "[deep snow] on: depth %.1f ground %.1f drifts %.2f softness %.2f distance %.0f",
						  g_params.depth, g_params.ground, g_params.drifts, g_params.softness, g_params.distance );
		}

		const auto pawn = systems::g_local.get( ).pawn;
		if ( !pawn || !systems::g_view.has_camera( ) ) return;
		const auto eye = systems::g_view.origin( );
		if ( !std::isfinite( eye.x ) || !std::isfinite( eye.y ) || !std::isfinite( eye.z ) || std::fabs( eye.x ) > 60000.0f || std::fabs( eye.y ) > 60000.0f )
			return;

		// Sliders: espera assentar 300 ms antes de remontar tudo.
		const params cur = read_params( );
		if ( !same_shape( cur, g_params ) )
		{
			if ( !g_pending_valid || !same_shape( cur, g_pending ) ) { g_pending = cur; g_pending_since = now; g_pending_valid = true; }
			else if ( now - g_pending_since > std::chrono::milliseconds( 300 ) )
			{
				g_params = cur;
				g_pending_valid = false;
				++g_param_key;
			}
		}
		else g_pending_valid = false;
		g_params.distance = cur.distance;
		const params& p = g_params;

		// Orcamento: alto nos 4 s depois de ligar (carrega em volta rapido).
		const bool warm = now - g_enabled_at < std::chrono::seconds( 4 );
		const auto budget = std::chrono::microseconds( warm ? 9000 : 2500 );
		const auto deadline = now + budget;

		// 1) Tiles desejados (raio em volta da camera).
		const int r_tiles = static_cast< int >( std::ceil( p.distance / k_tile ) ) + 1;
		const int ctx = static_cast< int >( std::floor( eye.x / k_tile ) ), cty = static_cast< int >( std::floor( eye.y / k_tile ) );
		for ( int ty = cty - r_tiles; ty <= cty + r_tiles; ++ty )
			for ( int tx = ctx - r_tiles; tx <= ctx + r_tiles; ++tx )
			{
				if ( !desired( tx, ty, eye.x, eye.y, p.distance ) ) continue;
				const auto key = tile_key( tx, ty );
				if ( g_tiles.contains( key ) || g_tiles.size( ) >= k_max_tiles ) continue;
				auto t = std::make_unique<tile>( );
				t->tx = tx; t->ty = ty;
				publish_sky( *t, false );
				g_tiles.emplace( key, std::move( t ) );
			}

		// 2) Despejo: longe demais.
		for ( auto it = g_tiles.begin( ); it != g_tiles.end( ); )
		{
			auto& t = *it->second;
			t.dist = tile_dist( t.tx, t.ty, eye.x, eye.y );
			if ( t.dist > p.distance + k_tile * 2.5f )
			{
				if ( t.published ) publish_remove( it->first );
				it = g_tiles.erase( it );
			}
			else ++it;
		}

		if ( g_sky_republish.exchange( false, std::memory_order_relaxed ) )
			for ( auto& [ k, t ] : g_tiles ) publish_sky( *t, t->done );

		tracer tr{};
		tr.init( pawn );
		if ( !tr.ok ) return;

		// 3) Traces: o mais perto ainda nao tracado.
		{
			const auto t0 = clock::now( );
			const auto trace_deadline = t0 + budget * 6 / 10;
			while ( clock::now( ) < trace_deadline )
			{
				tile* best = nullptr;
				for ( auto& [ k, t ] : g_tiles )
					if ( !t->done && ( !best || t->dist < best->dist ) ) best = t.get( );
				if ( !best ) break;
				if ( !trace_tile( *best, tr, eye.z, trace_deadline ) ) break;
				publish_sky( *best, true );
			}
			g_sec_trace_ms += std::chrono::duration<double, std::milli>( clock::now( ) - t0 ).count( );
		}

		// 4) Montagem: tile pronto com vizinhos prontos (ou fora do raio).
		if ( mesh_on )
		{
			const auto t0 = clock::now( );
			for ( int guard = 0; guard < 32 && clock::now( ) < deadline; ++guard )
			{
				tile* best = nullptr;
				unsigned best_mask = 0;
				for ( auto& [ k, t ] : g_tiles )
				{
					if ( !t->done ) continue;
					if ( !t->any ) { if ( t->published ) { publish_remove( k ); t->published = false; } t->built_key = g_param_key; continue; }
					const unsigned mask = neighbor_mask( *t );
					if ( t->built_key == g_param_key && t->built_mask == mask ) continue;
					// Vizinho desejado ainda sem trace: espera (borda sairia com beirada falsa).
					bool waiting = false;
					for ( int dy = -1; dy <= 1 && !waiting; ++dy )
						for ( int dx = -1; dx <= 1 && !waiting; ++dx )
						{
							if ( !dx && !dy ) continue;
							const tile* n = find_tile( t->tx + dx, t->ty + dy );
							if ( n ? !n->done : desired( t->tx + dx, t->ty + dy, eye.x, eye.y, p.distance ) && g_tiles.size( ) < k_max_tiles ) waiting = true;
						}
					if ( waiting ) continue;
					if ( !best || t->dist < best->dist ) { best = t.get( ); best_mask = mask; }
				}
				if ( !best ) break;
				std::shared_ptr<mesh_cpu> mesh{};
				if ( !build_tile( *best, p, tr, deadline, mesh ) ) break;
				best->built_key = g_param_key;
				best->built_mask = best_mask;
				++g_sec_builds;
				if ( mesh && !mesh->i.empty( ) ) { publish_mesh( std::move( mesh ) ); best->published = true; }
				else if ( best->published ) { publish_remove( tile_key( best->tx, best->ty ) ); best->published = false; }
			}
			g_sec_build_ms += std::chrono::duration<double, std::milli>( clock::now( ) - t0 ).count( );
		}

		log_second( );
	}

	void on_level_shutdown( )
	{
		clear_everything( );
	}

	// ── render ──

	namespace {

		struct deep_snow_cb
		{
			float row0[ 4 ], row1[ 4 ], row3[ 4 ];
			float depth[ 4 ];      // A, B, sparkle, tempo
			float eye[ 4 ];        // xyz, ganho HDR
			float color[ 4 ];
			float misc[ 4 ];       // teto do ganho, nevoa densidade, nevoa distancia, raio
			float fog_color[ 4 ];  // rgb, poeira
			float flags[ 4 ];      // exposicao suavizada valida
		};
		static_assert( sizeof( deep_snow_cb ) == 144 );

		bool ensure_gpu( ID3D11Device* device )
		{
			if ( device != g_device )
			{
				release_gpu( );
				g_device = device;
				g_gpu_failed = false;
			}
			if ( g_gpu_failed ) return false;
			if ( g_vs && g_ps && g_il && g_cb && g_blend && g_ds[ 0 ] && g_ds[ 1 ] && g_rs ) return true;
			g_gpu_failed = true;
			if ( FAILED( device->CreateVertexShader( g_postfx_vs_deep_snow_bytecode, sizeof( g_postfx_vs_deep_snow_bytecode ), nullptr, &g_vs ) ) ) return false;
			if ( FAILED( device->CreatePixelShader( g_postfx_ps_deep_snow_bytecode, sizeof( g_postfx_ps_deep_snow_bytecode ), nullptr, &g_ps ) ) ) return false;
			const D3D11_INPUT_ELEMENT_DESC layout[ ]{
				{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "NORMAL", 0, DXGI_FORMAT_R8G8B8A8_SNORM, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "TEXCOORD", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			};
			if ( FAILED( device->CreateInputLayout( layout, 3, g_postfx_vs_deep_snow_bytecode, sizeof( g_postfx_vs_deep_snow_bytecode ), &g_il ) ) ) return false;
			D3D11_BUFFER_DESC bd{};
			bd.ByteWidth = sizeof( deep_snow_cb );
			bd.Usage = D3D11_USAGE_DYNAMIC;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			if ( FAILED( device->CreateBuffer( &bd, nullptr, &g_cb ) ) ) return false;
			D3D11_BLEND_DESC blend{};
			blend.AlphaToCoverageEnable = TRUE;   // neve fina = manchas no MSAA
			blend.RenderTarget[ 0 ].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			if ( FAILED( device->CreateBlendState( &blend, &g_blend ) ) ) return false;
			for ( int r = 0; r < 2; ++r )
			{
				D3D11_DEPTH_STENCIL_DESC ds{};
				ds.DepthEnable = TRUE;
				ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
				ds.DepthFunc = r ? D3D11_COMPARISON_GREATER_EQUAL : D3D11_COMPARISON_LESS_EQUAL;
				if ( FAILED( device->CreateDepthStencilState( &ds, &g_ds[ r ] ) ) ) return false;
			}
			D3D11_RASTERIZER_DESC rs{};
			rs.FillMode = D3D11_FILL_SOLID;
			rs.CullMode = D3D11_CULL_NONE;
			rs.DepthClipEnable = TRUE;
			rs.MultisampleEnable = TRUE;
			if ( FAILED( device->CreateRasterizerState( &rs, &g_rs ) ) ) return false;
			g_gpu_failed = false;
			diag::writef( diag::level::info, "[deep snow] gpu pipeline ready" );
			return true;
		}

		void release_tile( gpu_tile& g )
		{
			safe_release( g.vb );
			safe_release( g.ib );
			g_gpu_bytes.fetch_sub( std::min<std::uint64_t>( g.bytes, g_gpu_bytes.load( ) ), std::memory_order_relaxed );
			g.bytes = 0;
		}

		void drain_queue( ID3D11Device* device )
		{
			std::vector<std::shared_ptr<mesh_cpu>> uploads;
			std::vector<std::uint64_t> removes;
			bool clear = false;
			{
				std::scoped_lock lock( g_mtx );
				uploads.swap( g_uploads );
				removes.swap( g_removes );
				clear = g_clear_all;
				g_clear_all = false;
			}
			if ( clear )
			{
				for ( auto& [ k, g ] : g_gpu ) release_tile( g );
				g_gpu.clear( );
				g_upload_backlog.clear( );
				g_gpu_bytes.store( 0 );
			}
			for ( const auto k : removes )
			{
				std::erase_if( g_upload_backlog, [ k ]( const auto& m ) { return m->key == k; } );
				const auto it = g_gpu.find( k );
				if ( it != g_gpu.end( ) ) { release_tile( it->second ); g_gpu.erase( it ); }
			}
			for ( auto& m : uploads )
			{
				// Versao mais nova do mesmo tile substitui a da fila.
				std::erase_if( g_upload_backlog, [ &m ]( const auto& q ) { return q->key == m->key; } );
				g_upload_backlog.push_back( std::move( m ) );
			}
			int budget = 24;
			while ( !g_upload_backlog.empty( ) && budget-- > 0 )
			{
				auto m = std::move( g_upload_backlog.front( ) );
				g_upload_backlog.erase( g_upload_backlog.begin( ) );
				gpu_tile g{};
				D3D11_BUFFER_DESC vd{};
				vd.ByteWidth = static_cast< UINT >( m->v.size( ) * sizeof( vertex ) );
				vd.Usage = D3D11_USAGE_IMMUTABLE;
				vd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
				D3D11_SUBRESOURCE_DATA vdat{ m->v.data( ), 0, 0 };
				// Tile com ate 65535 vertices (quase todos): indices de 16 bits.
				std::vector<std::uint16_t> i16;
				const bool idx16 = m->v.size( ) <= 0xFFFF;
				if ( idx16 ) i16.assign( m->i.begin( ), m->i.end( ) );
				D3D11_BUFFER_DESC id{};
				id.ByteWidth = static_cast< UINT >( idx16 ? i16.size( ) * sizeof( std::uint16_t ) : m->i.size( ) * sizeof( std::uint32_t ) );
				id.Usage = D3D11_USAGE_IMMUTABLE;
				id.BindFlags = D3D11_BIND_INDEX_BUFFER;
				D3D11_SUBRESOURCE_DATA idat{ idx16 ? static_cast< const void* >( i16.data( ) ) : static_cast< const void* >( m->i.data( ) ), 0, 0 };
				g.index_format = idx16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
				if ( !vd.ByteWidth || !id.ByteWidth
					 || FAILED( device->CreateBuffer( &vd, &vdat, &g.vb ) ) || FAILED( device->CreateBuffer( &id, &idat, &g.ib ) ) )
				{
					safe_release( g.vb ); safe_release( g.ib );
					continue;
				}
				g.count = static_cast< UINT >( m->i.size( ) );
				g.bytes = vd.ByteWidth + id.ByteWidth;
				std::memcpy( g.lo, m->lo, sizeof( g.lo ) );
				std::memcpy( g.hi, m->hi, sizeof( g.hi ) );
				const auto it = g_gpu.find( m->key );
				if ( it != g_gpu.end( ) ) { release_tile( it->second ); it->second = g; }
				else g_gpu.emplace( m->key, g );
				g_gpu_bytes.fetch_add( g.bytes, std::memory_order_relaxed );
			}
		}

		// AABB fora de algum plano do frustum (linhas da matriz)?
		[[nodiscard]] bool culled( const double m[ 4 ][ 4 ], const float lo[ 3 ], const float hi[ 3 ] )
		{
			double planes[ 5 ][ 4 ]{};
			for ( int k = 0; k < 4; ++k )
			{
				planes[ 0 ][ k ] = m[ 3 ][ k ] + m[ 0 ][ k ];
				planes[ 1 ][ k ] = m[ 3 ][ k ] - m[ 0 ][ k ];
				planes[ 2 ][ k ] = m[ 3 ][ k ] + m[ 1 ][ k ];
				planes[ 3 ][ k ] = m[ 3 ][ k ] - m[ 1 ][ k ];
				planes[ 4 ][ k ] = m[ 3 ][ k ];
			}
			for ( const auto& pl : planes )
			{
				const double x = pl[ 0 ] >= 0.0 ? hi[ 0 ] : lo[ 0 ];
				const double y = pl[ 1 ] >= 0.0 ? hi[ 1 ] : lo[ 1 ];
				const double z = pl[ 2 ] >= 0.0 ? hi[ 2 ] : lo[ 2 ];
				if ( pl[ 0 ] * x + pl[ 1 ] * y + pl[ 2 ] * z + pl[ 3 ] < 0.0 ) return true;
			}
			return false;
		}

	} // namespace

	bool draw( const draw_ctx& c )
	{
		if ( !c.context || !c.device || !c.rtv || !c.dsv ) return false;
		if ( !ensure_gpu( c.device ) ) return false;
		drain_queue( c.device );
		if ( g_gpu.empty( ) ) return false;

		const auto& w = settings::g_world.m_weather;
		deep_snow_cb cb{};
		for ( int k = 0; k < 4; ++k )
		{
			cb.row0[ k ] = static_cast< float >( c.m[ 0 ][ k ] );
			cb.row1[ k ] = static_cast< float >( c.m[ 1 ][ k ] );
			cb.row3[ k ] = static_cast< float >( c.m[ 3 ][ k ] );
		}
		cb.depth[ 0 ] = static_cast< float >( c.depth_a );
		cb.depth[ 1 ] = static_cast< float >( c.depth_b );
		cb.depth[ 2 ] = clampf( w.snow_cover_sparkle.value, 0.0f, 1.0f, 0.5f );
		cb.depth[ 3 ] = c.time;
		cb.eye[ 0 ] = c.eye[ 0 ]; cb.eye[ 1 ] = c.eye[ 1 ]; cb.eye[ 2 ] = c.eye[ 2 ];
		cb.eye[ 3 ] = 3.2f;   // ganho sobre a luz local (escala HDR: ver PS)
		const auto col = w.snow_cover_color.value.to_float( );
		for ( int k = 0; k < 4; ++k ) cb.color[ k ] = col[ k ];
		cb.misc[ 0 ] = 2.8f;
		cb.misc[ 1 ] = w.fog_enabled.value ? clampf( w.fog_density.value, 0.0f, 1.0f, 0.0f ) : 0.0f;
		cb.misc[ 2 ] = clampf( w.fog_draw_distance.value, 200.0f, 30000.0f, 8000.0f );
		const float radius = clampf( w.deep_snow_distance.value, 1024.0f, 8192.0f, 3072.0f );
		cb.misc[ 3 ] = radius + k_tile * 0.5f;
		const auto fog = w.fog_color.value.to_float( );
		cb.fog_color[ 0 ] = fog[ 0 ]; cb.fog_color[ 1 ] = fog[ 1 ]; cb.fog_color[ 2 ] = fog[ 2 ];
		// Poeira: so com espessura bem fina no chao (nivel dusting).
		cb.fog_color[ 3 ] = 1.0f - smooth( 0.6f, 1.6f, clampf( w.deep_snow_ground.value, 0.0f, 8.0f, 2.0f ) );
		cb.flags[ 0 ] = c.exposure_srv ? 1.0f : 0.0f;

		auto* ctx = c.context;
		D3D11_MAPPED_SUBRESOURCE map{};
		if ( FAILED( ctx->Map( g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &map ) ) ) return false;
		std::memcpy( map.pData, &cb, sizeof( cb ) );
		ctx->Unmap( g_cb, 0 );

		// Estado que o chamador NAO salva: IA (VB/IB), CB do VS, e os SRVs de
		// todos os estagios (ligar o DSV da cena como escrita solta qualquer SRV
		// dessa textura em VS/PS/CS; o cache de estado do motor acharia que
		// continua ligado). Devolvidos no fim.
		ID3D11Buffer* old_vb{}; UINT old_stride{}, old_offset{};
		ID3D11Buffer* old_ib{}; DXGI_FORMAT old_ib_fmt{}; UINT old_ib_off{};
		ID3D11Buffer* old_vs_cb{};
		constexpr UINT k_slots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
		ID3D11ShaderResourceView* old_vs_srv[ k_slots ]{};
		ID3D11ShaderResourceView* old_ps_srv[ k_slots ]{};
		ID3D11ShaderResourceView* old_cs_srv[ k_slots ]{};
		ctx->IAGetVertexBuffers( 0, 1, &old_vb, &old_stride, &old_offset );
		ctx->IAGetIndexBuffer( &old_ib, &old_ib_fmt, &old_ib_off );
		ctx->VSGetConstantBuffers( 0, 1, &old_vs_cb );
		ctx->VSGetShaderResources( 0, k_slots, old_vs_srv );
		ctx->PSGetShaderResources( 0, k_slots, old_ps_srv );
		ctx->CSGetShaderResources( 0, k_slots, old_cs_srv );

		D3D11_VIEWPORT vp{};
		vp.Width = static_cast< float >( c.width );
		vp.Height = static_cast< float >( c.height );
		vp.MinDepth = 0.0f;
		vp.MaxDepth = 1.0f;
		// SRVs da cena primeiro desligados de tudo (o depth nao pode ficar de entrada).
		ID3D11ShaderResourceView* nulls[ k_slots ]{};
		ctx->VSSetShaderResources( 0, k_slots, nulls );
		ctx->PSSetShaderResources( 0, k_slots, nulls );
		ctx->CSSetShaderResources( 0, k_slots, nulls );
		ctx->OMSetRenderTargets( 1, &c.rtv, c.dsv );
		ctx->RSSetViewports( 1, &vp );
		ctx->RSSetState( g_rs );
		const FLOAT factor[ 4 ]{};
		ctx->OMSetBlendState( g_blend, factor, 0xffffffff );
		ctx->OMSetDepthStencilState( g_ds[ c.reversed ? 1 : 0 ], 0 );
		ctx->IASetInputLayout( g_il );
		ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
		ctx->GSSetShader( nullptr, nullptr, 0 );
		ctx->HSSetShader( nullptr, nullptr, 0 );
		ctx->DSSetShader( nullptr, nullptr, 0 );
		ctx->VSSetShader( g_vs, nullptr, 0 );
		ctx->PSSetShader( g_ps, nullptr, 0 );
		ctx->VSSetConstantBuffers( 0, 1, &g_cb );
		ID3D11Buffer* pcbs[ 2 ]{ g_cb, c.depth_cb };
		ctx->PSSetConstantBuffers( 0, 2, pcbs );
		ID3D11ShaderResourceView* srvs[ 5 ]{ c.scene_srv, nullptr, c.exposure_srv, nullptr, c.lin_srv };
		ctx->PSSetShaderResources( 0, 5, srvs );
		ID3D11SamplerState* smps[ 2 ]{ c.smp_linear, c.smp_point };
		ctx->PSSetSamplers( 0, 2, smps );

		const UINT stride = sizeof( vertex ), offset = 0;
		unsigned drawn = 0;
		for ( auto& [ k, g ] : g_gpu )
		{
			if ( !g.vb || !g.ib || !g.count ) continue;
			if ( culled( c.m, g.lo, g.hi ) ) continue;
			ctx->IASetVertexBuffers( 0, 1, &g.vb, &stride, &offset );
			ctx->IASetIndexBuffer( g.ib, g.index_format, 0 );
			ctx->DrawIndexed( g.count, 0, 0 );
			++drawn;
		}

		// Devolve: DSV desligado ANTES de religar os SRVs antigos.
		ctx->OMSetRenderTargets( 0, nullptr, nullptr );
		ctx->PSSetShaderResources( 0, k_slots, nulls );
		ctx->VSSetShaderResources( 0, k_slots, old_vs_srv );
		ctx->PSSetShaderResources( 0, k_slots, old_ps_srv );
		ctx->CSSetShaderResources( 0, k_slots, old_cs_srv );
		ctx->IASetVertexBuffers( 0, 1, &old_vb, &old_stride, &old_offset );
		ctx->IASetIndexBuffer( old_ib, old_ib_fmt, old_ib_off );
		ctx->VSSetConstantBuffers( 0, 1, &old_vs_cb );
		safe_release( old_vb );
		safe_release( old_ib );
		safe_release( old_vs_cb );
		for ( auto*& r : old_vs_srv ) safe_release( r );
		for ( auto*& r : old_ps_srv ) safe_release( r );
		for ( auto*& r : old_cs_srv ) safe_release( r );
		return drawn > 0;
	}

	void set_sky_map_wanted( bool wanted ) { g_sky_wanted.store( wanted, std::memory_order_relaxed ); }

	ID3D11ShaderResourceView* sky_map( ID3D11Device* device, ID3D11DeviceContext* context )
	{
		if ( !device || !context ) return nullptr;
		if ( device != g_sky_device )
		{
			safe_release( g_sky_srv );
			safe_release( g_sky_tex );
			g_sky_device = device;
			std::scoped_lock lock( g_mtx );
			g_sky_reset = true;   // textura nova: tudo desconhecido + blocos ja publicados se perderam
		}
		if ( !g_sky_tex )
		{
			D3D11_TEXTURE2D_DESC td{};
			td.Width = td.Height = k_sky_n;
			td.MipLevels = td.ArraySize = 1;
			td.Format = DXGI_FORMAT_R32_FLOAT;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			if ( FAILED( device->CreateTexture2D( &td, nullptr, &g_sky_tex ) )
				 || FAILED( device->CreateShaderResourceView( g_sky_tex, nullptr, &g_sky_srv ) ) )
			{
				safe_release( g_sky_srv );
				safe_release( g_sky_tex );
				return nullptr;
			}
			std::scoped_lock lock( g_mtx );
			g_sky_reset = true;
			g_sky_republish.store( true, std::memory_order_relaxed );
		}

		std::vector<sky_block> blocks;
		bool reset = false;
		{
			std::scoped_lock lock( g_mtx );
			blocks.swap( g_sky_blocks );
			reset = g_sky_reset;
			g_sky_reset = false;
		}
		if ( reset )
		{
			// Linha a linha (8 KB por vez): nada de 16 MB de uma vez na pilha/heap.
			std::vector<float> row( k_sky_n, k_sky_unknown );
			for ( UINT y = 0; y < static_cast< UINT >( k_sky_n ); ++y )
			{
				const D3D11_BOX box{ 0, y, 0, static_cast< UINT >( k_sky_n ), y + 1, 1 };
				context->UpdateSubresource( g_sky_tex, 0, &box, row.data( ), k_sky_n * sizeof( float ), 0 );
			}
		}
		for ( const auto& b : blocks )
		{
			if ( !b.h || b.h->size( ) != static_cast< std::size_t >( k_n * k_n ) ) continue;
			const UINT x0 = static_cast< UINT >( ( b.tx * k_n ) & ( k_sky_n - 1 ) );
			const UINT y0 = static_cast< UINT >( ( b.ty * k_n ) & ( k_sky_n - 1 ) );
			const D3D11_BOX box{ x0, y0, 0, x0 + k_n, y0 + k_n, 1 };
			context->UpdateSubresource( g_sky_tex, 0, &box, b.h->data( ), k_n * sizeof( float ), 0 );
		}
		return g_sky_srv;
	}

	void trim( )
	{
		if ( enabled( ) ) return;
		bool pending = !g_gpu.empty( ) || !g_upload_backlog.empty( );
		{
			std::scoped_lock lock( g_mtx );
			pending |= !g_uploads.empty( ) || !g_removes.empty( ) || g_clear_all;
			g_uploads.clear( );
			g_removes.clear( );
			g_clear_all = false;
		}
		if ( !pending ) return;
		for ( auto& [ k, g ] : g_gpu ) release_tile( g );
		g_gpu.clear( );
		g_upload_backlog.clear( );
		g_gpu_bytes.store( 0 );
	}

	void release_gpu( )
	{
		for ( auto& [ k, g ] : g_gpu ) release_tile( g );
		g_gpu.clear( );
		g_upload_backlog.clear( );
		g_gpu_bytes.store( 0 );
		safe_release( g_vs );
		safe_release( g_ps );
		safe_release( g_il );
		safe_release( g_cb );
		safe_release( g_blend );
		safe_release( g_ds[ 0 ] );
		safe_release( g_ds[ 1 ] );
		safe_release( g_rs );
		g_device = nullptr;
		safe_release( g_sky_srv );
		safe_release( g_sky_tex );
		g_sky_device = nullptr;
	}

} // namespace features::world::deep_snow
