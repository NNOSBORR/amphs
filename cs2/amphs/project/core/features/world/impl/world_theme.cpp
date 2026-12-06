#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string_view>
#include <unordered_map>
#include "../world_theme.hpp"
#include "material_clone.hpp"

// Visao geral em ../world_theme.hpp. Fluxo igual ao surface_weather.cpp:
//   render (on_draw) -> so LOOKUP na tabela material -> slot publicada pela
//     thread do jogo (sem lock, sem ler memoria do material). Desconhecido vai
//     pra fila; slot sem clone do tema atual marca pedido e desenha o original
//     (ou o clone do tema anterior, ate o novo existir: sem piscar).
//   jogo (on_frame_stage) -> precache das texturas do tema (1 por tick),
//     classificacao validada por VirtualQuery (material_clone::vmem), clones
//     com orcamento de tempo; mudou tint/escala: espera o slider assentar.

namespace features::world::world_theme {

	namespace {

		using namespace material_clone;

		constexpr const char* k_default_ao = "materials/default/default_ao_tga_559f1ac6.vtex";
		constexpr const char* k_default_metal = "materials/default/default_metal_tga_af1d7118.vtex";

		constexpr int k_theme_count = static_cast< int >( k_themes.size( ) );
		constexpr int k_surface_count = static_cast< int >( k_surfaces.size( ) );

		// ── settings ─────────────────────────────────────────────────────────

		[[nodiscard]] float clamp_finite( float value, float lo, float hi, float fallback ) noexcept
		{
			return std::isfinite( value ) ? std::clamp( value, lo, hi ) : fallback;
		}

		[[nodiscard]] std::uint32_t mix_signature( std::uint32_t a, std::uint32_t b ) noexcept
		{
			auto h = a * 0x9E3779B1u ^ ( b + 0x7F4A7C15u + ( a << 6 ) + ( a >> 2 ) );
			h ^= h >> 15;
			h *= 0x2C1B3C6Du;
			h ^= h >> 12;
			return h | 1u; // 0 = "nunca construido"
		}

		struct mode_state
		{
			bool on{};
			int theme{};                      // so nome/log; -1 = custom
			int floor{};                      // indice em k_surfaces
			int wall{};
			int apply{};                      // 0 chao, 1 + paredes, 2 + props
			std::array<float, 3> tint{ 1.0f, 1.0f, 1.0f };
			float scale{ 1.0f };
			std::uint32_t sig{};
		};

		// Tudo que entra no KV do clone, quantizado (os valores usados no build
		// SAO os quantizados: mesma assinatura = mesmo material). Cor em 5 bits
		// por canal, brilho em passos de 0.05, escala em passos de 0.05.
		[[nodiscard]] mode_state current_mode( )
		{
			const auto& s = settings::g_world.m_scene;
			mode_state m{};
			m.on = s.world_theme.value;
			if ( !m.on ) return m;
			// preset = chao/parede/tint do tema; custom = superficies escolhidas a mao
			const bool custom = s.world_theme_mode.value == 1;
			m.theme = custom ? -1 : std::clamp( s.world_theme_index.value, 0, k_theme_count - 1 );
			if ( custom )
			{
				m.floor = std::clamp( s.world_theme_floor.value, 0, k_surface_count - 1 );
				m.wall = std::clamp( s.world_theme_wall.value, 0, k_surface_count - 1 );
			}
			else
			{
				const auto& t = k_themes[ static_cast< std::size_t >( m.theme ) ];
				m.floor = t.floor;
				m.wall = t.wall;
			}
			m.apply = std::clamp( s.world_theme_apply.value, 0, 2 );
			const auto bright_q = static_cast< std::uint32_t >( std::lround( clamp_finite( s.world_theme_brightness.value, 0.2f, 2.0f, 1.0f ) * 20.0f ) );
			const auto scale_q = static_cast< std::uint32_t >( std::lround( clamp_finite( s.world_theme_scale.value, 0.25f, 4.0f, 1.0f ) * 20.0f ) );
			m.scale = static_cast< float >( scale_q ) / 20.0f;
			const auto user = s.world_theme_tint.value.to_float( );
			constexpr std::array<float, 3> k_white{ 1.0f, 1.0f, 1.0f };
			const auto& base = custom ? k_white : k_themes[ static_cast< std::size_t >( m.theme ) ].tint;
			std::uint32_t tint_bits{};
			for ( int i = 0; i < 3; ++i )
			{
				const auto q = static_cast< std::uint32_t >( std::lround( clamp_finite( user[ i ], 0.0f, 1.0f, 1.0f ) * 31.0f ) );
				tint_bits |= q << ( i * 5 );
				m.tint[ i ] = base[ i ] * ( static_cast< float >( q ) / 31.0f ) * ( static_cast< float >( bright_q ) / 20.0f );
			}
			// tint do tema entra pelo indice (custom = 0): mesmas superficies com tint diferente
			m.sig = mix_signature( tint_bits | static_cast< std::uint32_t >( m.floor ) << 15 | static_cast< std::uint32_t >( m.wall ) << 22,
				static_cast< std::uint32_t >( m.theme + 1 ) * 100000u + bright_q * 1000u + scale_q );
			return m;
		}

		// ── classificacao (thread do jogo) ───────────────────────────────────

		// Fora do tema: personagens/armas/efeitos/UI, vidro/agua/folhagem,
		// luzes e tudo que e "desenho" em cima de superficie (placa, decal,
		// marcacao). Os clones do proprio amphs (neve, chams) tambem.
		[[nodiscard]] bool vetoed( std::string_view path ) noexcept
		{
			constexpr std::string_view path_veto[]{
				"characters/", "weapons/", "sticker", "skybox", "/sky_", "3dsky", "/effects/", "/particle",
				"/decals/", "/overlays/", "/tools/", "/dev/", "materials/amphs_", "amphs", "panorama", "/ui/", "/spray",
				"/blood", "models/chicken", "models/hostage", "models/player", "models/inventory", "viewmodel", "/glass/",
				"/water", "/nature/", "/foliage", "/vegetation", "/trees" };
			if ( contains_any( path, path_veto ) ) return true;
			const auto slash = path.rfind( '/' );
			const auto leaf = slash == std::string_view::npos ? path : path.substr( slash + 1 );
			if ( leaf.empty( ) ) return true;
			constexpr std::string_view leaf_veto[]{
				"glass", "window", "water", "liquid", "puddle", "caustic", "foliage", "leaf", "leaves", "tree_",
				"_tree", "trees", "bush", "ivy", "vine", "plant", "flower", "sky", "light", "lamp", "glow", "emit",
				"neon", "sign", "logo", "poster", "banner", "decal", "overlay", "graffiti", "mural", "stripe",
				"marking", "tape", "_arrow", "arrow_", "wire", "cable", "chain", "rope", "fence", "grate", "grating",
				"mesh", "shadow", "monitor", "screen", "tv_", "_tv", "fire", "flame", "smoke", "cloud",
				"fog", "fx_", "_fx", "blend_modulate", "spec_", "cubemap", "reflect" };
			if ( leaf == "black" || leaf.starts_with( "black_" ) || contains( leaf, "black_simple" ) || contains( leaf, "black_unlit" ) ) return true;
			return contains_any( leaf, leaf_veto );
		}

		constexpr std::uint8_t k_role_floor = 1;
		constexpr std::uint8_t k_role_wall = 2;
		constexpr std::uint8_t k_role_prop = 4;      // + floor ou wall: qual textura

		// ── slots ────────────────────────────────────────────────────────────

		constexpr std::size_t k_slots = 6144;
		constexpr std::uint16_t k_none = 0xFFFF;
		constexpr std::size_t k_create_cap = 9000; // por mapa
		constexpr std::size_t k_clone_cache = 4;   // assinaturas guardadas por slot

		struct cached_clone
		{
			std::uintptr_t material{};
			std::uint32_t sig{};
		};

		struct slot
		{
			std::atomic<std::uintptr_t> original{};
			std::atomic<std::uintptr_t> clone{};     // em uso (render le)
			std::atomic<std::uint32_t> clone_sig{};
			std::atomic<std::uint32_t> failed_sig{};
			std::atomic<std::uint8_t> role{};
			std::atomic<bool> request{};
			// So thread do jogo.
			family fam{};
			char name[ 112 ]{};
			std::array<cached_clone, k_clone_cache> cache{};
			std::uint8_t cache_next{};
		};

		std::array<slot, k_slots> g_slots{};
		std::atomic<std::uint32_t> g_slot_count{};

		// material -> indice do slot | k_none. Escritor unico = thread do jogo
		// (grava value e DEPOIS key, release); o render le key (acquire).
		constexpr std::size_t k_table_size = 16384; // potencia de 2
		constexpr std::size_t k_table_limit = 12000;
		constexpr std::size_t k_max_probe = 64;

		[[nodiscard]] std::size_t hash_pointer( std::uintptr_t pointer ) noexcept
		{
			std::uint64_t h = pointer;
			h ^= h >> 33;
			h *= 0xFF51AFD7ED558CCDull;
			h ^= h >> 33;
			return static_cast< std::size_t >( h );
		}

		struct table_entry
		{
			std::atomic<std::uintptr_t> key{};
			std::atomic<std::uint16_t> value{ k_none };
		};
		std::array<table_entry, k_table_size> g_table{};
		std::size_t g_table_used{};              // thread do jogo
		std::atomic<bool> g_table_full{};

		[[nodiscard]] bool table_find( std::uintptr_t key, std::uint16_t& value )
		{
			auto index = hash_pointer( key );
			for ( std::size_t step = 0; step < k_max_probe; ++step, ++index )
			{
				const auto& entry = g_table[ index & ( k_table_size - 1 ) ];
				const auto stored = entry.key.load( std::memory_order_acquire );
				if ( stored == key )
				{
					value = entry.value.load( std::memory_order_relaxed );
					return true;
				}
				if ( !stored ) return false;
			}
			return false;
		}

		bool table_insert( std::uintptr_t key, std::uint16_t value )
		{
			if ( g_table_used >= k_table_limit )
			{
				g_table_full.store( true, std::memory_order_relaxed );
				return false;
			}
			auto index = hash_pointer( key );
			for ( std::size_t step = 0; step < k_max_probe; ++step, ++index )
			{
				auto& entry = g_table[ index & ( k_table_size - 1 ) ];
				const auto stored = entry.key.load( std::memory_order_relaxed );
				if ( stored == key ) return true;
				if ( stored ) continue;
				entry.value.store( value, std::memory_order_relaxed );
				entry.key.store( key, std::memory_order_release );
				++g_table_used;
				return true;
			}
			return false;
		}

		// Fila render -> jogo, direto-mapeada pelo hash (dedup de graca; colisao
		// so sobrescreve, o perdedor volta no proximo frame).
		constexpr std::size_t k_pending = 4096;
		std::array<std::atomic<std::uintptr_t>, k_pending> g_pending{};
		std::atomic<bool> g_pending_dirty{};

		void enqueue( std::uintptr_t material )
		{
			auto& pending = g_pending[ hash_pointer( material ) & ( k_pending - 1 ) ];
			if ( pending.load( std::memory_order_relaxed ) != material )
			{
				pending.store( material, std::memory_order_relaxed );
			}
			if ( !g_pending_dirty.load( std::memory_order_relaxed ) )
			{
				g_pending_dirty.store( true, std::memory_order_relaxed );
			}
		}

		// Estado da thread do jogo.
		std::unordered_map<std::uintptr_t, std::uint8_t> g_attempts{};
		std::uint32_t g_class_logs{};
		std::uint32_t g_build_logs{};
		bool g_slots_full_warned{};
		bool g_cap_warned{};
		std::size_t g_created{};
		std::size_t g_failed{};
		std::uint32_t g_map_serial{};
		std::vector<param> g_param_scratch{};
		std::atomic<bool> g_loading{};

		// Texturas das superficies em uso: precache 1 por tick (sincrono; as de
		// 4096 pesam). Flag por superficie ja carregada neste mapa.
		std::array<std::uint8_t, k_surfaces.size( )> g_surface_loaded{}; // bit0 cor, bit1 normal
		std::uint8_t g_defaults_loaded{};                                 // bit0 ao, bit1 metal

		[[nodiscard]] bool textures_ready( int floor, int wall )
		{
			if ( g_surface_loaded[ floor ] == 3 && g_surface_loaded[ wall ] == 3 && g_defaults_loaded == 3 ) return true;
			if ( !can_precache( ) ) return false;
			// so uma textura por tick
			const auto load = [ ]( std::uint8_t& done, std::uint8_t bit, const char* path )
				{
					const auto start = std::chrono::steady_clock::now( );
					precache_texture( path );
					done |= bit;
					diag::writef( diag::level::info, "[world theme] precache '%s' %.2f ms", path,
						std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now( ) - start ).count( ) );
				};
			if ( !( g_defaults_loaded & 1 ) ) { load( g_defaults_loaded, 1, k_default_ao ); return false; }
			if ( !( g_defaults_loaded & 2 ) ) { load( g_defaults_loaded, 2, k_default_metal ); return false; }
			for ( const int index : { floor, wall } )
			{
				auto& done = g_surface_loaded[ static_cast< std::size_t >( index ) ];
				const auto& surface = k_surfaces[ static_cast< std::size_t >( index ) ];
				if ( !( done & 1 ) ) { load( done, 1, surface.color ); return false; }
				if ( !( done & 2 ) ) { load( done, 2, surface.normal ); return false; }
			}
			return true;
		}

		void register_material( std::uintptr_t material )
		{
			std::uint16_t known{};
			if ( table_find( material, known ) ) return;

			char name[ 192 ]{};
			if ( !material_name( material, name, sizeof( name ) ) )
			{
				if ( g_attempts.size( ) > 4096 ) g_attempts.clear( );
				if ( ++g_attempts[ material ] >= 3 ) (void) table_insert( material, k_none );
				return;
			}
			const std::string_view path{ name };
			material_scan scan{};
			const char* why = nullptr;
			if ( vetoed( path ) ) why = "name veto";
			else if ( !scan_material( material, scan ) ) why = "no kv table";
			else if ( scan.special( ) ) why = scan.special_why( );
			else if ( scan.fam == family::none ) why = scan.shader_found ? "unsupported shader" : "unknown shader";

			std::uint8_t role{};
			if ( !why )
			{
				const bool model = contains( path, "/models/" ) || path.starts_with( "models/" );
				const auto tier = floor_tier( path );
				const bool floor = tier >= 1 && tier <= 3;
				role = static_cast< std::uint8_t >( ( floor ? k_role_floor : k_role_wall ) | ( model ? k_role_prop : 0 ) );
			}
			if ( g_class_logs++ < 2000 )
			{
				diag::writef( diag::level::info, "[world theme] mat %s family=%s '%s'",
					why ? why : ( role & k_role_prop ) ? ( role & k_role_floor ? "prop-floor" : "prop" ) : ( role & k_role_floor ? "floor" : "wall" ),
					family_name( scan.fam ), name );
			}
			if ( why )
			{
				(void) table_insert( material, k_none );
				return;
			}

			const auto index = g_slot_count.load( std::memory_order_relaxed );
			if ( index >= k_slots )
			{
				if ( !g_slots_full_warned )
				{
					g_slots_full_warned = true;
					logging::console::print( xs( "[world theme] slots full ({}), remaining materials stay vanilla" ), k_slots );
				}
				(void) table_insert( material, k_none );
				return;
			}
			auto& s = g_slots[ index ];
			s.fam = scan.fam;
			std::memset( s.name, 0, sizeof( s.name ) );
			std::memcpy( s.name, name, std::min( std::strlen( name ), sizeof( s.name ) - 1 ) );
			s.cache = {};
			s.cache_next = 0;
			s.clone.store( 0, std::memory_order_relaxed );
			s.clone_sig.store( 0, std::memory_order_relaxed );
			s.failed_sig.store( 0, std::memory_order_relaxed );
			s.request.store( false, std::memory_order_relaxed );
			s.role.store( role, std::memory_order_relaxed );
			s.original.store( material, std::memory_order_release );
			g_slot_count.store( index + 1, std::memory_order_release );
			(void) table_insert( material, static_cast< std::uint16_t >( index ) );
		}

		[[nodiscard]] bool wanted( std::uint8_t role, int apply ) noexcept
		{
			if ( role & k_role_prop ) return apply >= 2;
			if ( role & k_role_wall ) return apply >= 1;
			return ( role & k_role_floor ) != 0;
		}

		// ── clone ────────────────────────────────────────────────────────────

		[[nodiscard]] std::array<float, 4> scaled_uv( const override_set& o, std::string_view name, float scale )
		{
			auto v = o.vector( name, { 1.0f, 1.0f, 0.0f, 0.0f } );
			v[ 0 ] *= scale;
			v[ 1 ] *= scale;
			return v;
		}

		void apply_theme( family fam, override_set& o, const surface_textures& tex, const mode_state& m )
		{
			const std::array<float, 4> white{ 1.0f, 1.0f, 1.0f, 0.0f };
			const std::array<float, 4> tint{ m.tint[ 0 ], m.tint[ 1 ], m.tint[ 2 ], 0.0f };
			const bool rescale = std::fabs( m.scale - 1.0f ) > 0.01f;

			switch ( fam )
			{
			case family::env:
			case family::env_blend:
				// Todas as camadas com a mesma textura: a mistura por pintura de
				// vertice / altura do artista deixa de importar (altura original
				// fica, so decide qual camada — iguais).
				o.set_vector( "g_vColorTint", tint );
				for ( int layer = 1; layer <= 3; ++layer )
				{
					const auto suffix = std::to_string( layer );
					if ( !o.has( "g_tColor" + suffix ) ) continue;
					o.set_texture( "g_tColor" + suffix, tex.color );
					o.set_texture( "g_tNormal" + suffix, tex.normal );
					o.set_int( "g_nColorCorrectionMode" + suffix, 0 );
					o.set_vector( "g_vTextureColorTint" + suffix, white );
					o.set_int( "g_bMetalness" + suffix, 0 );
					o.set_float( "g_fTextureRoughnessBrightness" + suffix, 1.0f );
					o.set_float( "g_fTextureRoughnessContrast" + suffix, 1.0f );
					if ( rescale ) o.set_vector( "g_vTexCoordScale" + suffix, scaled_uv( o, "g_vTexCoordScale" + suffix, m.scale ) );
				}
				if ( o.has( "F_SHARED_COLOR_OVERLAY" ) ) o.set_int( "F_SHARED_COLOR_OVERLAY", 0 );
				break;

			case family::lmg:
				o.set_texture( "g_tColor", tex.color );
				o.set_texture( "g_tLayer1NormalRoughness", tex.normal );
				if ( o.has( "g_tLayer1AmbientOcclusion" ) ) o.set_texture( "g_tLayer1AmbientOcclusion", k_default_ao );
				o.set_vector( "g_vLayer1Tint", tint );
				o.set_vector( "g_vLayer1RoughnessBrightnessContrast", { 0.0f, 1.0f, 0.0f, 0.0f } );
				if ( o.has( "g_tLayer2Color" ) )
				{
					o.set_texture( "g_tLayer2Color", tex.color );
					o.set_texture( "g_tLayer2NormalRoughness", tex.normal );
					if ( o.has( "g_tLayer2AmbientOcclusion" ) ) o.set_texture( "g_tLayer2AmbientOcclusion", k_default_ao );
					o.set_vector( "g_vLayer2Tint", tint );
					if ( o.has( "g_vLayer2RoughnessBrightnessContrast" ) ) o.set_vector( "g_vLayer2RoughnessBrightnessContrast", { 0.0f, 1.0f, 0.0f, 0.0f } );
					if ( rescale )
					{
						o.set_vector( "g_vLayer2TexCoordScale", scaled_uv( o, "g_vLayer2TexCoordScale", m.scale ) );
						o.set_vector( "g_vLayer2NormalTexCoordScale", scaled_uv( o, "g_vLayer2NormalTexCoordScale", m.scale ) );
					}
				}
				if ( o.has( "g_vColorTint" ) ) o.set_vector( "g_vColorTint", white );
				o.set_float( "g_flMetalness", 0.0f );
				if ( o.has( "F_DETAILTEXTURE" ) ) o.set_int( "F_DETAILTEXTURE", 0 );
				if ( rescale )
				{
					o.set_vector( "g_vLayer1TexCoordScale", scaled_uv( o, "g_vLayer1TexCoordScale", m.scale ) );
					o.set_vector( "g_vLayer1NormalTexCoordScale", scaled_uv( o, "g_vLayer1NormalTexCoordScale", m.scale ) );
				}
				break;

			case family::complex:
			case family::vlg:
				o.set_texture( "g_tColor", tex.color );
				o.set_texture( "g_tNormal", tex.normal );
				o.set_vector( "g_vColorTint", tint );
				if ( o.has( "g_tAmbientOcclusion" ) ) o.set_texture( "g_tAmbientOcclusion", k_default_ao );
				if ( o.has( "g_tMetalness" ) ) o.set_texture( "g_tMetalness", k_default_metal );
				if ( o.has( "F_METALNESS_TEXTURE" ) ) o.set_int( "F_METALNESS_TEXTURE", 0 );
				if ( fam == family::complex ) o.set_float( "g_flMetalness", 0.0f );
				if ( o.has( "F_TINT_MASK" ) ) o.set_int( "F_TINT_MASK", 0 );
				if ( o.has( "F_DETAIL_TEXTURE" ) ) o.set_int( "F_DETAIL_TEXTURE", 0 );
				if ( o.has( "F_DECAL_TEXTURE" ) ) o.set_int( "F_DECAL_TEXTURE", 0 );
				if ( fam == family::vlg ) o.set_vector( "g_vRoughnessAdjustBrightnessContrast", { 0.0f, 1.0f, 0.0f, 0.0f } );
				if ( rescale )
				{
					o.set_vector( "g_vTexCoordScale", scaled_uv( o, "g_vTexCoordScale", m.scale ) );
					if ( fam == family::vlg ) o.set_vector( "g_vNormalTexCoordScale", scaled_uv( o, "g_vNormalTexCoordScale", m.scale ) );
				}
				break;

			default:
				break;
			}
		}

		double g_tick_build_ms{};

		[[nodiscard]] std::uintptr_t build_clone( slot& s, std::uintptr_t original, const mode_state& m )
		{
			if ( g_created >= k_create_cap )
			{
				if ( !g_cap_warned )
				{
					g_cap_warned = true;
					logging::console::print( xs( "[world theme] material cap reached ({} this map) - rebuilds paused until map change" ), k_create_cap );
				}
				return 0;
			}
			if ( !read_params( original, g_param_scratch ) ) return 0;

			const auto role = s.role.load( std::memory_order_relaxed );
			const auto& surface = k_surfaces[ static_cast< std::size_t >( ( role & k_role_floor ) ? m.floor : m.wall ) ];
			override_set overrides{ g_param_scratch };
			apply_theme( s.fam, overrides, surface, m );
			const auto kv = overrides.build( family_shader( s.fam ) );

			const auto name = std::format( "materials/amphs_theme/t{}_{:x}_{:08x}.vmat", g_map_serial, original, m.sig );
			const auto start = std::chrono::steady_clock::now( );
			const auto material = systems::materials::load( kv.c_str( ), name.c_str( ) );
			const auto ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now( ) - start ).count( );
			g_tick_build_ms += ms;
			++g_created;
			if ( g_build_logs++ < 300 )
			{
				diag::writef( diag::level::info, "[world theme] %s '%s' family=%s surface=%s kv=%zu %.2f ms -> %p",
					material ? "built" : "FAILED", s.name, family_name( s.fam ), surface.name, kv.size( ), ms, reinterpret_cast< void* >( material ) );
			}
			return material;
		}

		// ── estado do tick ───────────────────────────────────────────────────

		bool g_was_on{};
		bool g_new_map{ true };
		std::uint32_t g_seen_sig{};
		std::chrono::steady_clock::time_point g_sig_since{};
		std::chrono::steady_clock::time_point g_warm_until{};
		std::chrono::steady_clock::time_point g_next_summary{};
		std::size_t g_reported{ static_cast< std::size_t >( -1 ) };

	} // namespace

	bool active( )
	{
		return settings::g_world.m_scene.world_theme.value;
	}

	status_info status( )
	{
		status_info out{};
		const auto m = current_mode( );
		const auto count = g_slot_count.load( std::memory_order_acquire );
		for ( std::uint32_t i = 0; i < count; ++i )
		{
			const auto& s = g_slots[ i ];
			if ( !s.original.load( std::memory_order_relaxed ) || !wanted( s.role.load( std::memory_order_relaxed ), m.apply ) ) continue;
			++out.surfaces;
			if ( s.clone.load( std::memory_order_relaxed ) && s.clone_sig.load( std::memory_order_relaxed ) == m.sig ) ++out.ready;
		}
		out.loading = g_loading.load( std::memory_order_relaxed );
		return out;
	}

	void on_draw( std::uintptr_t batch, int batch_count )
	{
		if ( !batch || batch_count <= 0 || batch_count > ( 1 << 20 ) )
		{
			return;
		}
		const auto m = current_mode( );
		if ( !m.on )
		{
			return;
		}

		for ( int i = 0; i < batch_count; ++i )
		{
			// Primitiva do scenesystem: 0x70 bytes, material em +0x20 e copia em +0x28.
			const auto mesh = batch + static_cast< std::size_t >( i ) * 0x70;
			const auto material = memory::safe_read<std::uintptr_t>( mesh + 0x20 );
			if ( !material || !*material )
			{
				continue;
			}

			std::uint16_t index{};
			if ( !table_find( *material, index ) )
			{
				if ( !g_table_full.load( std::memory_order_relaxed ) ) enqueue( *material );
				continue;
			}
			if ( index == k_none || index >= g_slot_count.load( std::memory_order_acquire ) )
			{
				continue;
			}
			auto& s = g_slots[ index ];
			if ( s.original.load( std::memory_order_acquire ) != *material || !wanted( s.role.load( std::memory_order_relaxed ), m.apply ) )
			{
				continue;
			}

			const auto replacement = s.clone.load( std::memory_order_acquire );
			if ( ( !replacement || s.clone_sig.load( std::memory_order_relaxed ) != m.sig ) && !s.request.load( std::memory_order_relaxed ) )
			{
				s.request.store( true, std::memory_order_relaxed );
			}
			if ( !replacement )
			{
				continue;
			}
			(void) memory::safe_write<std::uintptr_t>( mesh + 0x20, replacement );
			(void) memory::safe_write<std::uintptr_t>( mesh + 0x28, replacement );
		}
	}

	void on_frame_stage( )
	{
		const auto m = current_mode( );
		const auto now = std::chrono::steady_clock::now( );
		if ( !m.on )
		{
			g_was_on = false;
			g_seen_sig = 0;
			g_loading.store( false, std::memory_order_relaxed );
			return;
		}
		if ( !g_was_on || g_new_map )
		{
			g_was_on = true;
			g_new_map = false;
			g_warm_until = now + std::chrono::seconds{ 3 };
		}
		const bool warm = now < g_warm_until;

		vmem::reset_cache( );
		g_tick_build_ms = 0.0;

		// Classificacao dos materiais vistos pelo render.
		if ( g_pending_dirty.exchange( false, std::memory_order_relaxed ) )
		{
			const auto deadline = now + std::chrono::microseconds{ warm ? 4000 : 1000 };
			const int max_items = warm ? 2048 : 160;
			int done = 0;
			for ( auto& pending : g_pending )
			{
				if ( !pending.load( std::memory_order_relaxed ) ) continue;
				if ( done >= max_items || std::chrono::steady_clock::now( ) >= deadline )
				{
					g_pending_dirty.store( true, std::memory_order_relaxed );
					break;
				}
				const auto material = pending.exchange( 0, std::memory_order_relaxed );
				if ( !material ) continue;
				register_material( material );
				++done;
			}
		}

		const bool textures = textures_ready( m.floor, m.wall );
		g_loading.store( !textures, std::memory_order_relaxed );
		if ( !textures )
		{
			return;
		}

		// Tema novo / primeira vez: sem espera. Slider (tint, brilho, escala):
		// espera assentar, cada passo viraria um clone por material.
		constexpr auto k_settle = std::chrono::milliseconds{ 300 };
		if ( m.sig != g_seen_sig )
		{
			g_sig_since = g_seen_sig ? now : now - k_settle;
			g_seen_sig = m.sig;
			g_warm_until = std::max( g_warm_until, now + std::chrono::seconds{ 2 } );
		}
		if ( now - g_sig_since < k_settle )
		{
			return;
		}

		const auto count = g_slot_count.load( std::memory_order_acquire );
		const auto deadline = std::chrono::steady_clock::now( ) + std::chrono::microseconds{ warm ? 8000 : 2500 };
		const int max_builds = warm ? 64 : 10;
		int builds = 0;
		// Pedidos do render primeiro (o que esta na tela), depois o resto adiantado.
		for ( int pass = 0; pass < 2; ++pass )
		{
			for ( std::uint32_t index = 0; index < count; ++index )
			{
				auto& s = g_slots[ index ];
				const auto original = s.original.load( std::memory_order_acquire );
				if ( !original || !wanted( s.role.load( std::memory_order_relaxed ), m.apply ) ) continue;
				const bool requested = s.request.load( std::memory_order_relaxed );
				if ( pass == 0 && !requested ) continue;
				if ( s.clone.load( std::memory_order_relaxed ) && s.clone_sig.load( std::memory_order_relaxed ) == m.sig )
				{
					s.request.store( false, std::memory_order_relaxed );
					continue;
				}
				if ( s.failed_sig.load( std::memory_order_relaxed ) == m.sig )
				{
					s.request.store( false, std::memory_order_relaxed );
					continue;
				}
				bool reused = false;
				for ( const auto& entry : s.cache )
				{
					if ( entry.material && entry.sig == m.sig )
					{
						s.clone_sig.store( m.sig, std::memory_order_relaxed );
						s.clone.store( entry.material, std::memory_order_release );
						reused = true;
						break;
					}
				}
				if ( reused )
				{
					s.request.store( false, std::memory_order_relaxed );
					continue;
				}
				if ( builds >= max_builds || std::chrono::steady_clock::now( ) >= deadline ) continue;
				const auto material = build_clone( s, original, m );
				++builds;
				if ( material )
				{
					s.cache[ s.cache_next++ % k_clone_cache ] = { material, m.sig };
					s.clone_sig.store( m.sig, std::memory_order_relaxed );
					s.clone.store( material, std::memory_order_release );
				}
				else
				{
					s.failed_sig.store( m.sig, std::memory_order_relaxed );
					++g_failed;
				}
				s.request.store( false, std::memory_order_relaxed );
			}
		}

		if ( now >= g_next_summary && g_created != g_reported )
		{
			g_next_summary = now + std::chrono::seconds{ 2 };
			g_reported = g_created;
			logging::console::print( xs( "[world theme] {}: slots={} built={} failed={}" ),
				m.theme >= 0 ? k_themes[ static_cast< std::size_t >( m.theme ) ].name : "custom", count, g_created - g_failed, g_failed );
		}
	}

	void on_level_shutdown( )
	{
		// Slots primeiro (render com indice velho ve original == 0 e desiste),
		// depois tabela e fila.
		g_slot_count.store( 0, std::memory_order_release );
		for ( auto& s : g_slots )
		{
			s.original.store( 0, std::memory_order_release );
			s.clone.store( 0, std::memory_order_relaxed );
			s.clone_sig.store( 0, std::memory_order_relaxed );
			s.failed_sig.store( 0, std::memory_order_relaxed );
			s.request.store( false, std::memory_order_relaxed );
			s.role.store( 0, std::memory_order_relaxed );
			s.cache = {};
			s.cache_next = 0;
		}
		for ( auto& entry : g_table )
		{
			entry.key.store( 0, std::memory_order_release );
			entry.value.store( k_none, std::memory_order_relaxed );
		}
		g_table_used = 0;
		g_table_full.store( false, std::memory_order_relaxed );
		for ( auto& pending : g_pending )
		{
			pending.store( 0, std::memory_order_relaxed );
		}
		g_pending_dirty.store( false, std::memory_order_relaxed );
		g_attempts.clear( );
		g_class_logs = 0;
		g_build_logs = 0;
		g_slots_full_warned = false;
		g_cap_warned = false;
		g_created = 0;
		g_failed = 0;
		g_reported = static_cast< std::size_t >( -1 );
		// Texturas e materiais criados morrem com o mapa: precache de novo, e o
		// nome dos clones leva o serial do mapa (nunca reusa nome).
		g_surface_loaded = {};
		g_defaults_loaded = 0;
		// "random each map": sorteia o proximo tema (preset) no teardown do mapa.
		auto& scene = settings::g_world.m_scene;
		if ( scene.world_theme.value && scene.world_theme_random.value )
		{
			auto seed = static_cast< std::uint64_t >( std::chrono::steady_clock::now( ).time_since_epoch( ).count( ) );
			seed ^= seed >> 29;
			seed *= 0xBF58476D1CE4E5B9ull;
			seed ^= seed >> 32;
			auto next = static_cast< int >( seed % static_cast< std::uint64_t >( k_theme_count ) );
			if ( next == scene.world_theme_index.value ) next = ( next + 1 ) % k_theme_count;
			scene.world_theme_index.value = next;
			scene.world_theme_mode.value = 0;
		}
		g_seen_sig = 0;
		g_new_map = true;
		++g_map_serial;
		g_param_scratch.clear( );
		vmem::reset_cache( );
	}

} // namespace features::world::world_theme
