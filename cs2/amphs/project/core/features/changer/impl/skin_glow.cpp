#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/threadpool/threadpool.hpp>
#include <utilities/game_path.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/skin_glow.hpp>
#include <core/features/changer/skin_glow_gen.hpp>
#include <core/features/world/shader_materials_table.hpp>
#include <core/features/world/sky_shader.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>

// Material glow: ver skin_glow.hpp. Aqui: escolha do alvo (faca/arma ativa do local no HUD),
// texturas (worker grava, thread do jogo precacheia), materiais csgo_effects por passe e o
// estado publicado pro generate_primitives (threads de render).

namespace features::changer {

	namespace {

		namespace pack = skin_glow_pack;
		namespace gen = skin_glow_gen;
		namespace gp = skin_glow_presets;
		namespace sm = features::world::shader_materials;

		constexpr int k_knife_count{ static_cast< int >( sizeof( pack::k_knives ) / sizeof( pack::k_knives[ 0 ] ) ) };
		constexpr int k_material_cap{ 600 };     // por mapa (presets x passes x velocidades das facas usadas)
		constexpr int k_first_order{ 20 };       // draw_order das passes (depois das layers do chams de arma)
		constexpr const char* k_dir{ "materials/chams/glow" };
		constexpr const char* k_white_mask{ "materials/default/default_mask_tga_344101f8.vtex" };
		constexpr const char* k_white_color{ "materials/dev/primary_white_color_tga_21186c76.vtex" };

		// estado das texturas: 0 idle, 1 gerando (worker), 2 gravadas (falta precache), 3 prontas, 4 falhou
		enum : int { st_idle = 0, st_building, st_written, st_ready, st_failed };
		std::atomic<int> g_knife_state[ k_knife_count ]{};
		std::atomic<int> g_shared_state{ st_idle };
		std::atomic<std::uint32_t> g_serial{ 0 };
		const auto g_epoch = std::chrono::steady_clock::now( );
		constexpr std::int64_t k_stale_ms{ 400 };

		[[nodiscard]] std::int64_t now_ms( )
		{
			return std::chrono::duration_cast< std::chrono::milliseconds >( std::chrono::steady_clock::now( ) - g_epoch ).count( );
		}

		// ── entidades (mesma logica do skin_effects.cpp) ─────────────────────
		[[nodiscard]] std::uintptr_t lookup( std::uint32_t handle )
		{
			return ( handle && handle != 0xffffffffu ) ? systems::g_entities.lookup( handle ) : 0;
		}

		[[nodiscard]] std::uintptr_t active_weapon( std::uintptr_t pawn )
		{
			const auto services = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) ).value_or( 0 );
			if ( !services ) return 0;
			return lookup( memory::safe_read<std::uint32_t>( services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) ).value_or( 0 ) );
		}

		[[nodiscard]] std::uintptr_t hud_arms( std::uintptr_t pawn )
		{
			return lookup( memory::safe_read<std::uint32_t>( pawn + SCHEMA( "C_CSPlayerPawn", "m_hHudModelArms"_hash ) ).value_or( 0 ) );
		}

		// C_CS2HudModelWeapon (filho dos bracos) mostrando ESTA arma: handle da arma do mundo em +0x520
		// (mesmo offset de skin_effects::hud_for / weapon_models::hud_linked_weapon)
		[[nodiscard]] std::uintptr_t hud_for( std::uintptr_t arms, std::uintptr_t weapon )
		{
			constexpr std::ptrdiff_t k_world_weapon_handle{ 0x520 };
			const auto node = memory::safe_read<std::uintptr_t>( arms + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node ) return 0;
			auto child = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CGameSceneNode", "m_pChild"_hash ) ).value_or( 0 );
			for ( auto guard = 0; child > 0x10000 && guard < 64; ++guard )
			{
				const auto owner = memory::safe_read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pOwner"_hash ) ).value_or( 0 );
				if ( owner > 0x10000 )
				{
					const auto name = systems::g_entities.get_schema_name( owner );
					if ( name && fnv1a::runtime_hash( name ) == "C_CS2HudModelWeapon"_hash
						&& lookup( memory::safe_read<std::uint32_t>( owner + k_world_weapon_handle ).value_or( 0 ) ) == weapon )
					{
						return owner;
					}
				}
				child = memory::safe_read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pNextSibling"_hash ) ).value_or( 0 );
			}
			return 0;
		}

		// "weapons/models/knife/knife_karambit/weapon_knife_karambit.vmdl" -> "weapon_knife_karambit"
		[[nodiscard]] std::string model_key( std::uintptr_t entity )
		{
			const auto node = memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node ) return {};
			const auto name = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash )
				+ SCHEMA( "CModelState", "m_ModelName"_hash ) ).value_or( 0 );
			char buffer[ 256 ]{};
			if ( !name || !memory::safe_string( reinterpret_cast< const char* >( name ), buffer, sizeof( buffer ) ) ) return {};
			std::string s{ buffer };
			if ( const auto slash = s.find_last_of( "/\\" ); slash != std::string::npos ) s.erase( 0, slash + 1 );
			if ( const auto dot = s.find( '.' ); dot != std::string::npos ) s.resize( dot );
			if ( s.ends_with( "_ag2" ) ) s.resize( s.size( ) - 4 );
			return s;
		}

		[[nodiscard]] std::int16_t weapon_def( std::uintptr_t weapon )
		{
			const auto view = weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash );
			return static_cast< std::int16_t >( memory::safe_read<std::uint16_t>( view + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) ).value_or( 0 ) );
		}

		[[nodiscard]] bool shader_valid( int shader )
		{
			return shader >= 0 && shader < sm::k_slot_count;
		}

		// glow/shader configurado pra esse def? Checado ANTES de andar nos filhos do HUD (hud_for):
		// quem nao usa material glow nao paga nada por frame (igual skin_effects com fx.active( ))
		[[nodiscard]] bool glow_configured( int team, std::int16_t def )
		{
			if ( def <= 0 ) return false;
			const auto fx = settings::g_changer.skin_effects.get( team, def );
			return ( fx.glow_style >= 0 && fx.glow_style < gp::k_count ) || shader_valid( fx.shader );
		}

		// ── texturas ──────────────────────────────────────────────────────────
		[[nodiscard]] std::string knife_tex_name( int knife, int tex )
		{
			return std::string{ "amphs_glow_" } + pack::k_knives[ knife ].name + "_" + gen::k_knife_tex[ tex ];
		}

		[[nodiscard]] std::string shared_tex_name( int tex )
		{
			return std::string{ "amphs_glow_" } + gen::k_shared_tex[ tex ];
		}

		// grava so se mudou (mesmo conteudo de sessoes anteriores = nada a fazer)
		[[nodiscard]] bool write_if_changed( const std::filesystem::path& path, const gen::bytes& data )
		{
			std::error_code ec{};
			if ( std::filesystem::file_size( path, ec ) == data.size( ) && !ec )
			{
				std::ifstream in( path, std::ios::binary );
				gen::bytes old( data.size( ) );
				if ( in.read( reinterpret_cast< char* >( old.data( ) ), static_cast< std::streamsize >( old.size( ) ) ) && old == data )
				{
					return true;
				}
			}
			std::ofstream out( path, std::ios::binary | std::ios::trunc );
			out.write( reinterpret_cast< const char* >( data.data( ) ), static_cast< std::streamsize >( data.size( ) ) );
			out.close( );
			return !out.fail( );
		}

		[[nodiscard]] std::optional<std::filesystem::path> glow_dir( )
		{
			const auto game = game_path::csgo_directory( );
			if ( !game ) return std::nullopt;
			auto dir = *game / k_dir;
			std::error_code ec{};
			std::filesystem::create_directories( dir, ec );
			if ( ec ) return std::nullopt;
			return dir;
		}

		void build_shared_job( )
		{
			const auto started = std::chrono::steady_clock::now( );
			auto ok = true;
			const auto dir = glow_dir( );
			ok = dir.has_value( );
			for ( auto i = 0; ok && i < gen::k_shared_tex_count; ++i )
			{
				gen::bytes px, file;
				ok = gen::build_shared( i, px ) && gen::make_vtex( px, gen::k_shared_size, file )
					&& write_if_changed( *dir / ( shared_tex_name( i ) + ".vtex_c" ), file );
			}
			g_shared_state.store( ok ? st_written : st_failed, std::memory_order_release );
			logging::console::print( xs( "[skin glow] shared textures ok={} ms={}" ), ok,
				std::chrono::duration_cast< std::chrono::milliseconds >( std::chrono::steady_clock::now( ) - started ).count( ) );
		}

		void build_knife_job( int knife )
		{
			const auto started = std::chrono::steady_clock::now( );
			const auto dir = glow_dir( );
			std::array<gen::bytes, gen::k_knife_tex_count> tex{};
			auto ok = dir.has_value( ) && gen::build_knife( pack::k_knives[ knife ], tex );
			for ( auto i = 0; ok && i < gen::k_knife_tex_count; ++i )
			{
				gen::bytes file;
				ok = gen::make_vtex( tex[ i ], pack::k_size, file ) && write_if_changed( *dir / ( knife_tex_name( knife, i ) + ".vtex_c" ), file );
			}
			g_knife_state[ knife ].store( ok ? st_written : st_failed, std::memory_order_release );
			logging::console::print( xs( "[skin glow] knife textures {} ok={} ms={}" ), pack::k_knives[ knife ].name, ok,
				std::chrono::duration_cast< std::chrono::milliseconds >( std::chrono::steady_clock::now( ) - started ).count( ) );
		}

		// precache de textura solta: so na thread do jogo, antes do material resolver o resource:
		// (mesmo buffer do materials.cpp precache_texture / skybox)
		void precache( const std::string& path )
		{
			const auto init_path = PATTERN( patterns::init_particle_path_buffer );
			const auto precache_fn = PATTERN( patterns::resource_system_precache );
			if ( !init_path || !precache_fn || !addresses::globals::resource_system )
			{
				return;
			}
			struct buffer_string
			{
				std::uint32_t unknown1{};
				std::uint32_t unknown2{ 0xc00000c8 };
				union { std::uintptr_t ptr; std::uint8_t data[ 0xc8 ]; };
				std::uintptr_t unknown3{};
				std::uintptr_t unknown4{};
			} buffer{};
			memory::call<void>( init_path, &buffer, path.c_str( ) );
			buffer.unknown4 = 'xetv';
			memory::call<void>( precache_fn, addresses::globals::resource_system, &buffer, "" );
		}

		[[nodiscard]] float speed_of_level( int level )
		{
			constexpr float k_speeds[ 3 ]{ 0.5f, 1.0f, 2.0f };
			return k_speeds[ std::clamp( level, 0, 2 ) ];
		}

		[[nodiscard]] int level_of_speed( float speed )
		{
			return speed < 0.75f ? 0 : speed > 1.5f ? 2 : 1;
		}

		// ── material de uma passe ─────────────────────────────────────────────
		struct mask_out
		{
			std::string path{};
			float scale{ 1.0f };
			float pu{}, pv{};
		};

		[[nodiscard]] std::string build_kv( const gp::pass& ps, int knife, float speed )
		{
			const auto* k = knife >= 0 ? &pack::k_knives[ knife ] : nullptr;
			auto fresnel = ps.fresnel;
			float fmin = ps.fresnel_min, fmax = ps.fresnel_max, fexp = ps.fresnel_exp, ffall = ps.fresnel_falloff;

			mask_out masks[ 3 ]{};
			for ( auto i = 0; i < 3; ++i )
			{
				const auto& m = ps.masks[ i ];
				auto& o = masks[ i ];
				o.scale = m.scale;
				const auto t = static_cast< int >( m.texture );
				const auto first_knife = static_cast< int >( gp::tex::cov );
				const auto first_shared = static_cast< int >( gp::tex::noise );
				if ( m.texture == gp::tex::white )
				{
					o.path = k_white_mask;
				}
				else if ( t >= first_shared )
				{
					o.path = std::string{ k_dir } + "/" + shared_tex_name( t - first_shared ) + ".vtex";
				}
				else if ( k )
				{
					o.path = std::string{ k_dir } + "/" + knife_tex_name( knife, t - first_knife ) + ".vtex";
				}
				else
				{
					// generico (arma / modelo custom): modelo inteiro; bordas viram fresnel
					o.path = k_white_mask;
					if ( m.texture == gp::tex::scan )
					{
						o.path = std::string{ k_dir } + "/" + shared_tex_name( 3 ) + ".vtex"; // stripe
					}
					else if ( !ps.fresnel && ( m.texture == gp::tex::edge || m.texture == gp::tex::thin || m.texture == gp::tex::rim ) )
					{
						fresnel = true;
						fmin = 1.0f;
						fmax = 0.0f;
						fexp = m.texture == gp::tex::thin ? 3.0f : m.texture == gp::tex::rim ? 1.8f : 1.2f;
						ffall = m.texture == gp::tex::thin ? 2.5f : m.texture == gp::tex::rim ? 1.8f : 1.4f;
					}
				}

				switch ( m.kind )
				{
				case gp::pan::fixed:
					o.pu = m.pu * speed;
					o.pv = m.pv * speed;
					break;
				case gp::pan::scan:
					o.pu = ( k ? k->scan_pan[ 0 ] : 0.0f ) * speed;
					o.pv = ( k ? k->scan_pan[ 1 ] : -0.625f ) * speed;
					break;
				case gp::pan::flow:
					o.pu = ( k ? k->flow_dir[ 0 ] : 0.0f ) * gp::k_flow_speed * speed;
					o.pv = ( k ? k->flow_dir[ 1 ] : -1.0f ) * gp::k_flow_speed * speed;
					break;
				default:
					break;
				}
			}
			if ( !fresnel )
			{
				fmin = fmax = fexp = ffall = 1.0f;
			}

			std::string kv;
			kv.reserve( 1600 );
			kv += "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n{\n";
			kv += "\tshader = \"csgo_effects.vfx\"\n";
			kv += std::format( "\tF_ADDITIVE_BLEND = {}\n\tF_BLEND_MODE = 1\n\tF_TRANSLUCENT = 1\n", ps.additive ? 1 : 0 );
			kv += "\tF_IGNOREZ = 0\n\tF_DISABLE_Z_BUFFERING = 0\n\tF_RENDER_BACKFACES = 0\n";
			kv += "\tg_vColorTint = [1.0, 1.0, 1.0, 1.0]\n";
			kv += std::format( "\tg_flColorBoost = {:.3f}\n\tg_flOpacityScale = {:.3f}\n", ps.boost, ps.opacity );
			kv += std::format( "\tg_flFresnelExponent = {:.3f}\n\tg_flFresnelFalloff = {:.3f}\n\tg_flFresnelMin = {:.3f}\n\tg_flFresnelMax = {:.3f}\n",
				fexp, ffall, fmin, fmax );
			// fade por distancia neutro (lerp(1, 1) = 1 em qualquer distancia)
			kv += "\tg_flFadeMin = 1.0\n\tg_flFadeMax = 1.0\n";
			kv += std::format( "\tg_tColor = resource:\"{}\"\n", k_white_color );
			for ( auto i = 0; i < 3; ++i )
			{
				kv += std::format( "\tg_tMask{0} = resource:\"{1}\"\n\tg_vMask{0}Scale = [{2:.3f}, {2:.3f}]\n\tg_vMask{0}PanSpeed = [{3:.4f}, {4:.4f}]\n",
					i + 1, masks[ i ].path, masks[ i ].scale, masks[ i ].pu, masks[ i ].pv );
			}
			kv += "}\n";
			return kv;
		}

		// passe do shader: g_tColor = marcador (o hook de SRV entrega o shader ao vivo).
		// Modelo inteiro (arma / faca "whole"): csgo_unlitgeneric, que tem escala, rotacao e
		// rolagem de UV (ajustes do shader, settings::g_shader_tunes). So a lamina: csgo_effects
		// (mascara 1 = lamina; esse shader nao tem escala/rotacao de UV, so rolagem).
		[[nodiscard]] std::string build_shader_kv( int knife, const char* marker, int blend, const settings::shader_tune& t )
		{
			const auto rad = t.flow_angle * std::numbers::pi_v<float> / 180.0f;
			const auto flow = std::clamp( t.flow, 0.0f, 2.0f );
			if ( knife < 0 )
			{
				const auto scale = std::clamp( t.scale, 0.25f, 8.0f );
				std::string kv = "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n{\n";
				kv += "\tshader = \"csgo_unlitgeneric.vfx\"\n";
				// F_BLEND_MODE do unlitgeneric: 1 translucido, 4 aditivo
				kv += std::format( "\tF_RENDER_BACKFACES = 0\n\tF_PAINT_VERTEX_COLORS = 1\n\tF_TRANSLUCENT = 1\n\tF_BLEND_MODE = {}\n", blend == 1 ? 4 : 1 );
				kv += "\tg_vColorTint = [1.0, 1.0, 1.0, 1.0]\n";
				kv += std::format( "\tg_vTexCoordScale = [{0:.3f}, {0:.3f}]\n", scale );
				kv += std::format( "\tg_flTexCoordRotation = {:.2f}\n\tg_vTexCoordCenter = [0.5, 0.5]\n", std::clamp( t.rotation, -180.0f, 180.0f ) );
				kv += std::format( "\tg_vTexCoordScrollSpeed = [{:.4f}, {:.4f}]\n", std::cos( rad ) * flow, std::sin( rad ) * flow );
				kv += std::format( "\tg_tColor = resource:\"{}\"\n", marker );
				kv += "\tg_tNormal = resource:\"materials/default/default_normal_tga_7652cb.vtex\"\n";
				kv += "}\n";
				return kv;
			}
			const auto mask = std::string{ k_dir } + "/" + knife_tex_name( knife, 0 ) + ".vtex";
			std::string kv;
			kv.reserve( 1400 );
			kv += "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n{\n";
			kv += "\tshader = \"csgo_effects.vfx\"\n";
			kv += std::format( "\tF_ADDITIVE_BLEND = {}\n\tF_BLEND_MODE = 1\n\tF_TRANSLUCENT = 1\n", blend == 1 ? 1 : 0 );
			kv += "\tF_IGNOREZ = 0\n\tF_DISABLE_Z_BUFFERING = 0\n\tF_RENDER_BACKFACES = 0\n";
			kv += "\tg_vColorTint = [1.0, 1.0, 1.0, 1.0]\n";
			kv += std::format( "\tg_flColorBoost = {:.3f}\n\tg_flOpacityScale = 1.0\n", blend == 1 ? 1.6f : 1.0f );
			kv += "\tg_flFresnelExponent = 1.0\n\tg_flFresnelFalloff = 1.0\n\tg_flFresnelMin = 1.0\n\tg_flFresnelMax = 1.0\n";
			kv += "\tg_flFadeMin = 1.0\n\tg_flFadeMax = 1.0\n";
			kv += std::format( "\tg_tColor = resource:\"{}\"\n", marker );
			kv += std::format( "\tg_vTexCoordScrollSpeed = [{:.4f}, {:.4f}]\n", std::cos( rad ) * flow, std::sin( rad ) * flow );
			for ( auto i = 0; i < 3; ++i )
			{
				kv += std::format( "\tg_tMask{0} = resource:\"{1}\"\n\tg_vMask{0}Scale = [1.000, 1.000]\n\tg_vMask{0}PanSpeed = [0.0000, 0.0000]\n",
					i + 1, i == 0 ? mask : std::string{ k_white_mask } );
			}
			kv += "}\n";
			return kv;
		}

		// Revisao do ajuste do shader que o material usa: so troca depois de 250 ms parado
		// (thread do jogo). 0 = nunca visto -> usa a atual direto.
		std::uint32_t g_tune_used[ settings::shader_tune_field::k_slots ]{};
		std::uint32_t g_tune_seen[ settings::shader_tune_field::k_slots ]{};
		std::chrono::steady_clock::time_point g_tune_seen_at[ settings::shader_tune_field::k_slots ]{};
		bool g_tune_init[ settings::shader_tune_field::k_slots ]{};

		[[nodiscard]] std::uint32_t stable_tune_rev( int shader )
		{
			if ( shader < 0 || shader >= settings::shader_tune_field::k_slots ) return 0;
			const auto rev = settings::g_shader_tunes.tunes.revision( shader );
			const auto now = std::chrono::steady_clock::now( );
			if ( !g_tune_init[ shader ] )
			{
				g_tune_init[ shader ] = true;
				g_tune_used[ shader ] = g_tune_seen[ shader ] = rev;
				g_tune_seen_at[ shader ] = now;
			}
			if ( rev != g_tune_seen[ shader ] )
			{
				g_tune_seen[ shader ] = rev;
				g_tune_seen_at[ shader ] = now;
			}
			if ( g_tune_used[ shader ] != rev && now - g_tune_seen_at[ shader ] >= std::chrono::milliseconds( 250 ) )
				g_tune_used[ shader ] = rev;
			return g_tune_used[ shader ];
		}

		// faca cujas mascaras de lamina o pedido usa (-1 = nenhuma: generico/arma/faca inteira)
		[[nodiscard]] int mask_knife( int knife, int preset, int shader, int shader_area )
		{
			if ( knife < 0 ) return -1;
			return preset >= 0 || ( shader >= 0 && shader_area == 0 ) ? knife : -1;
		}

		[[nodiscard]] xdraw::color unpack( std::uint32_t c, float alpha )
		{
			xdraw::color out{ c };
			out.a = static_cast< std::uint8_t >( std::clamp( std::lround( alpha * 255.0f ), 0l, 255l ) );
			return out;
		}

		[[nodiscard]] xdraw::color hue( float h )
		{
			h -= std::floor( h );
			const auto channel = [ h ]( float n )
			{
				const auto k = std::fmod( n + h * 6.0f, 6.0f );
				return std::clamp( 1.0f - std::clamp( std::min( k, 4.0f - k ), 0.0f, 1.0f ), 0.0f, 1.0f );
			};
			return xdraw::color{ static_cast< std::uint8_t >( channel( 5.0f ) * 255.0f ), static_cast< std::uint8_t >( channel( 3.0f ) * 255.0f ),
				static_cast< std::uint8_t >( channel( 1.0f ) * 255.0f ), 255 };
		}

		[[nodiscard]] xdraw::color toward_white( xdraw::color c, float t )
		{
			const auto mix = [ t ]( std::uint8_t v ) { return static_cast< std::uint8_t >( std::lround( v + ( 255.0f - v ) * t ) ); };
			return xdraw::color{ mix( c.r ), mix( c.g ), mix( c.b ), c.a };
		}

	} // namespace

	// ── thread do jogo ───────────────────────────────────────────────────────

	void skin_glow::kick_textures( int knife )
	{
		int expected = st_idle;
		if ( g_shared_state.compare_exchange_strong( expected, st_building, std::memory_order_acq_rel ) )
		{
			// static do csgo_directory( ) com /Zc:threadSafeInit-: resolve aqui (thread do jogo)
			// antes de dois workers chamarem glow_dir( ) ao mesmo tempo
			( void )game_path::csgo_directory( );
			// job nao criado: falha (senao fica "gerando" pra sempre)
			if ( !threadpool::run( [ ] { build_shared_job( ); }, threadpool::job_priority::low ) )
				g_shared_state.store( st_failed, std::memory_order_release );
		}
		if ( knife >= 0 && knife < k_knife_count )
		{
			expected = st_idle;
			if ( g_knife_state[ knife ].compare_exchange_strong( expected, st_building, std::memory_order_acq_rel ) )
			{
				if ( !threadpool::run( [ knife ] { build_knife_job( knife ); }, threadpool::job_priority::low ) )
					g_knife_state[ knife ].store( st_failed, std::memory_order_release );
			}
		}
	}

	bool skin_glow::textures_ready( int knife )
	{
		this->kick_textures( knife );

		if ( g_shared_state.load( std::memory_order_acquire ) == st_written )
		{
			for ( auto i = 0; i < gen::k_shared_tex_count; ++i )
				precache( std::string{ k_dir } + "/" + shared_tex_name( i ) + ".vtex" );
			g_shared_state.store( st_ready, std::memory_order_release );
		}
		if ( g_shared_state.load( std::memory_order_acquire ) != st_ready )
		{
			return false;
		}
		if ( knife < 0 )
		{
			return true;
		}
		if ( g_knife_state[ knife ].load( std::memory_order_acquire ) == st_written )
		{
			for ( auto i = 0; i < gen::k_knife_tex_count; ++i )
				precache( std::string{ k_dir } + "/" + knife_tex_name( knife, i ) + ".vtex" );
			g_knife_state[ knife ].store( st_ready, std::memory_order_release );
		}
		return g_knife_state[ knife ].load( std::memory_order_acquire ) == st_ready;
	}

	std::uintptr_t skin_glow::material_for( int knife, int preset, int pass, int speed_level )
	{
		const auto key = ( static_cast< std::uint32_t >( knife + 1 ) << 16 ) | ( static_cast< std::uint32_t >( preset ) << 8 )
			| ( static_cast< std::uint32_t >( pass ) << 4 ) | static_cast< std::uint32_t >( speed_level );
		if ( const auto it = this->m_materials.find( key ); it != this->m_materials.end( ) )
		{
			return it->second;
		}
		if ( this->m_created >= k_material_cap )
		{
			return 0;
		}
		++this->m_created;

		const auto& ps = gp::k_presets[ preset ].passes[ pass ];
		const auto kv = build_kv( ps, knife, speed_of_level( speed_level ) );
		const auto name = std::format( "materials/dev/amphs_glow_{}_{}_{}_{}_{}.vmat", knife + 1, preset, pass, speed_level,
			g_serial.fetch_add( 1, std::memory_order_relaxed ) );
		const auto material = systems::materials::load( kv.c_str( ), name.c_str( ) );
		this->m_materials.emplace( key, material ); // 0 tambem fica: falha nao vira retry por frame
		logging::console::print( xs( "[skin glow] material {} knife={} preset={} pass={} speed={} -> {:x}" ), name,
			knife >= 0 ? pack::k_knives[ knife ].name : "generic", gp::k_presets[ preset ].name, pass, speed_level, material );
		return material;
	}

	std::uintptr_t skin_glow::shader_material_for( int knife, int shader, int blend )
	{
		if ( !shader_valid( shader ) )
		{
			return 0;
		}
		const auto rev = stable_tune_rev( shader );
		// bits: 31 shader | 26..21 faca+1 | 20..14 shader (7 bits, ate 128) | 13 blend | 12..0 revisao
		const auto key = 0x80000000u | ( static_cast< std::uint32_t >( knife + 1 ) << 21 ) | ( static_cast< std::uint32_t >( shader & 0x7F ) << 14 )
			| ( static_cast< std::uint32_t >( blend & 1 ) << 13 ) | ( rev & 0x1FFFu );
		if ( const auto it = this->m_materials.find( key ); it != this->m_materials.end( ) )
		{
			return it->second;
		}
		if ( this->m_created >= k_material_cap )
		{
			return 0;
		}
		++this->m_created;

		const auto& slot = sm::k_slots[ shader ];
		// grava os marcadores, liga o hook de SRV e precacheia antes do material resolver o resource
		systems::materials::precache_shader_marker( slot.path );
		const auto kv = build_shader_kv( knife, slot.path, blend, settings::g_shader_tunes.tunes.get( shader ) );
		const auto name = std::format( "materials/dev/amphs_glow_shader_{}_{}_{}_{}.vmat", knife + 1, shader, blend & 1,
			g_serial.fetch_add( 1, std::memory_order_relaxed ) );
		const auto material = systems::materials::load( kv.c_str( ), name.c_str( ) );
		this->m_materials.emplace( key, material ); // 0 tambem fica: falha nao vira retry por frame
		logging::console::print( xs( "[skin glow] shader material {} knife={} shader={} blend={} -> {:x}" ), name,
			knife >= 0 ? pack::k_knives[ knife ].name : "whole", slot.label, blend, material );
		return material;
	}

	void skin_glow::publish( int slot, const wanted& w, bool ready )
	{
		published p{};
		if ( ready && w.hud && ( w.preset >= 0 || shader_valid( w.shader ) ) )
		{
			p.hud = w.hud;
			p.preset = w.preset;
			if ( w.preset >= 0 )
			{
				p.count = std::min( gp::k_presets[ w.preset ].count, k_max_passes - 1 );
				for ( auto i = 0; i < p.count; ++i )
					p.materials[ i ] = this->material_for( w.knife, w.preset, i, w.speed_level );
			}
			if ( shader_valid( w.shader ) )
			{
				// so a lamina: o PS do fill ignoraria a mascara e pintaria a faca inteira
				if ( w.shader_area == 0 && w.knife >= 0 )
					features::world::sky_shader::block_fill( w.shader );
				p.shader_material = this->shader_material_for( w.shader_area == 0 ? w.knife : -1, w.shader, w.shader_blend );
				p.shader_opacity = w.shader_opacity;
				p.shader_additive = w.shader_blend == 1;
			}
			p.c1 = w.c1;
			p.c2 = w.c2;
			p.brightness = w.brightness;
			p.speed = w.speed;
		}
		{
			std::lock_guard lock{ this->m_mutex };
			this->m_pub[ slot ] = p;
		}
		this->m_hud[ slot ].store( p.hud, std::memory_order_release );
		this->m_stamp_ms[ slot ].store( now_ms( ), std::memory_order_release );

		const auto log_key = ( static_cast< std::uint64_t >( static_cast< std::uint16_t >( w.def ) ) << 32 )
			| ( static_cast< std::uint64_t >( static_cast< std::uint8_t >( w.preset + 1 ) ) << 24 )
			| ( static_cast< std::uint64_t >( static_cast< std::uint8_t >( w.knife + 1 ) ) << 16 ) | ( ready ? 1u : 0u ) | ( w.hud ? 2u : 0u )
			| ( static_cast< std::uint64_t >( static_cast< std::uint8_t >( w.shader + 1 ) ) << 40 ) | ( static_cast< std::uint64_t >( w.shader_blend & 1 ) << 48 )
			| ( static_cast< std::uint64_t >( w.shader_area & 1 ) << 49 );
		if ( log_key != this->m_log_key[ slot ] )
		{
			this->m_log_key[ slot ] = log_key;
			if ( w.preset >= 0 || shader_valid( w.shader ) )
			{
				logging::console::print( xs( "[skin glow] {} def={} preset={} shader={} knife={} entity={:x} ready={} passes={} mats={:x} {:x} {:x} {:x} shader_mat={:x}" ),
					slot == 0 ? "hud" : "preview", w.def, w.preset >= 0 ? gp::k_presets[ w.preset ].name : "none",
					shader_valid( w.shader ) ? sm::k_slots[ w.shader ].label : "none", w.knife >= 0 ? pack::k_knives[ w.knife ].name : "generic",
					w.hud, ready, p.count, p.materials[ 0 ], p.materials[ 1 ], p.materials[ 2 ], p.materials[ 3 ], p.shader_material );
			}
		}
	}

	skin_glow::wanted skin_glow::resolve( std::uintptr_t entity, std::int16_t def, int team )
	{
		wanted w{};
		w.def = def;
		if ( !entity || def <= 0 )
		{
			return w;
		}
		const auto fx = settings::g_changer.skin_effects.get( team, def );
		const auto has_glow = fx.glow_style >= 0 && fx.glow_style < gp::k_count;
		if ( !has_glow && !shader_valid( fx.shader ) )
		{
			return w;
		}
		const auto* item = g_econ_item_system.find_def( def );
		using category = econ_item_system::item_category;
		if ( !item || ( item->category != category::knife && item->category != category::gun ) )
		{
			return w;
		}

		w.hud = entity;
		w.preset = has_glow ? fx.glow_style : -1;
		if ( shader_valid( fx.shader ) )
		{
			w.shader = fx.shader;
			w.shader_blend = fx.shader_blend == 1 ? 1 : 0;
			w.shader_area = fx.shader_area == 1 ? 1 : 0;
			w.shader_opacity = std::clamp( fx.shader_opacity, 0.0f, 1.0f );
		}
		w.c1 = fx.glow_color;
		w.c2 = fx.glow_color2;
		w.brightness = std::clamp( fx.glow_brightness, 0.0f, 2.3f );
		w.speed = std::clamp( fx.glow_speed, 0.25f, 4.0f );
		w.speed_level = level_of_speed( w.speed );

		// faca stock -> mascara da lamina; resto (arma, modelo custom) -> generico.
		// A mascara segue o MODELO desenhado, nao o def: na troca/saque de faca o HUD ainda mostra
		// o modelo antigo por alguns frames (antes: modo generico piscava no modelo inteiro), e o
		// model changer pode por outra faca stock nesse def.
		if ( item->category == category::knife )
		{
			constexpr std::string_view k_prefix{ "weapon_knife_" };
			const auto key = model_key( entity );
			if ( key.starts_with( k_prefix ) )
			{
				const auto name = std::string_view{ key }.substr( k_prefix.size( ) );
				for ( auto i = 0; i < k_knife_count; ++i )
				{
					if ( name == pack::k_knives[ i ].name )
					{
						w.knife = i;
						break;
					}
				}
			}
		}
		return w;
	}

	void skin_glow::on_frame_stage_notify( )
	{
		const auto local = systems::g_local.get( );
		if ( !local.pawn )
		{
			this->publish( 0, wanted{}, false );
			this->publish( 1, wanted{}, false );
			return;
		}

		// 0: faca/arma ativa no HUD (so vivo)
		{
			wanted w{};
			if ( local.is_alive )
			{
				const auto weapon = active_weapon( local.pawn );
				const auto def = weapon ? weapon_def( weapon ) : std::int16_t{};
				if ( glow_configured( local.team, def ) )
				{
					if ( const auto arms = hud_arms( local.pawn ) )
					{
						w = this->resolve( hud_for( arms, weapon ), def, local.team );
					}
				}
			}
			this->publish( 0, w, w.hud && this->textures_ready( mask_knife( w.knife, w.preset, w.shader, w.shader_area ) ) );
		}

		// 1: painel de preview do menu (editor de skin, card de arma) — so com mapa carregado:
		// material criado aqui morre no level_shutdown (no menu principal nao ha esse ciclo)
		{
			wanted w{};
			if ( const auto preview = features::preview::preview_weapon_entity( ) )
			{
				w = this->resolve( preview, weapon_def( preview ), local.team );
			}
			this->publish( 1, w, w.hud && this->textures_ready( mask_knife( w.knife, w.preset, w.shader, w.shader_area ) ) );
		}
	}

	void skin_glow::on_level_shutdown( )
	{
		// materiais morrem com o mapa; o resource das texturas e re-precacheado no proximo uso
		this->m_materials.clear( );
		this->m_created = 0;
		{
			std::lock_guard lock{ this->m_mutex };
			this->m_pub[ 0 ] = published{};
			this->m_pub[ 1 ] = published{};
		}
		for ( auto slot = 0; slot < 2; ++slot )
		{
			this->m_hud[ slot ].store( 0, std::memory_order_release );
			this->m_log_key[ slot ] = ~0ull;
		}
		int ready = st_ready;
		g_shared_state.compare_exchange_strong( ready, st_written, std::memory_order_acq_rel );
		for ( auto& s : g_knife_state )
		{
			ready = st_ready;
			s.compare_exchange_strong( ready, st_written, std::memory_order_acq_rel );
		}
	}

	// ── threads de render ────────────────────────────────────────────────────

	bool skin_glow::wants( std::uintptr_t owner_entity ) const
	{
		if ( !owner_entity )
		{
			return false;
		}
		// chamado pra todo scene object do frame: compara ponteiro primeiro, relogio so no acerto
		for ( auto slot = 0; slot < 2; ++slot )
		{
			if ( this->m_hud[ slot ].load( std::memory_order_acquire ) == owner_entity
				&& now_ms( ) - this->m_stamp_ms[ slot ].load( std::memory_order_acquire ) < k_stale_ms )
			{
				return true;
			}
		}
		return false;
	}

	int skin_glow::passes( std::uintptr_t owner_entity, draw_pass* out, int max ) const
	{
		published p{};
		{
			std::lock_guard lock{ this->m_mutex };
			if ( !owner_entity )
			{
				return 0;
			}
			if ( this->m_pub[ 0 ].hud == owner_entity ) p = this->m_pub[ 0 ];
			else if ( this->m_pub[ 1 ].hud == owner_entity ) p = this->m_pub[ 1 ];
			else return 0;
		}
		auto n = 0;
		// shader primeiro (order mais baixa): as passes do glow somam por cima
		if ( p.shader_material && p.shader_opacity > 0.002f && n < max )
		{
			// cover (translucido): opacidade = alpha do primitivo. add (aditivo): o blend soma a cor e
			// IGNORA o alpha (slider andava e nada mudava) -> opacidade escala o RGB, alpha cheio
			// (alpha junto daria opacidade ao quadrado se o shader tambem multiplicar por ele).
			auto color = unpack( 0xFFFFFFFFu, p.shader_opacity );
			if ( p.shader_additive )
			{
				const auto v = static_cast< std::uint8_t >( std::clamp( std::lround( p.shader_opacity * 255.0f ), 0l, 255l ) );
				color = xdraw::color{ v, v, v, 255 };
			}
			out[ n++ ] = draw_pass{ p.shader_material, color, k_first_order };
		}
		if ( p.preset < 0 || p.preset >= gp::k_count || p.brightness <= 0.0f )
		{
			return n;
		}

		const auto& preset = gp::k_presets[ p.preset ];
		const auto seconds = static_cast< float >( std::fmod( std::chrono::duration<double>( std::chrono::steady_clock::now( ) - g_epoch ).count( ), 3600.0 ) );

		auto c1 = xdraw::color{ p.c1 };
		const auto c2 = xdraw::color{ p.c2 };
		auto amp = 1.0f;
		if ( preset.animation == gp::anim::rainbow )
		{
			c1 = hue( seconds * 0.25f * p.speed );
		}
		else if ( preset.animation == gp::anim::pulse )
		{
			amp = 0.35f + 0.65f * ( 0.5f + 0.5f * std::sin( seconds * 6.2831853f * 0.7f * p.speed ) );
		}

		for ( auto i = 0; i < p.count && n < max; ++i )
		{
			if ( !p.materials[ i ] )
			{
				continue;
			}
			const auto& ps = preset.passes[ i ];
			xdraw::color rgb{};
			switch ( ps.tint )
			{
			case gp::color::c1: rgb = c1; break;
			case gp::color::c2: rgb = c2; break;
			case gp::color::core: rgb = toward_white( c1, 0.7f ); break;
			case gp::color::white: rgb = xdraw::color{ 255, 255, 255, 255 }; break;
			case gp::color::black: rgb = xdraw::color{ 0, 0, 0, 255 }; break;
			case gp::color::pale: rgb = toward_white( c1, 0.85f ); break;
			}
			const auto alpha = ps.alpha < 0.0f ? std::clamp( p.brightness / 2.3f, 0.0f, 1.0f ) * amp : ps.alpha * std::min( p.brightness, 1.0f );
			if ( alpha <= 0.002f )
			{
				continue;
			}
			// passe aditivo: brilho no RGB com alpha cheio (mesmo resultado com blend SRC_ALPHA,ONE e
			// funciona tambem se o blend for ONE,ONE, que ignora o alpha); translucido: no alpha
			if ( ps.additive )
			{
				const auto a = std::clamp( alpha, 0.0f, 1.0f );
				rgb = xdraw::color{ static_cast< std::uint8_t >( rgb.r * a ), static_cast< std::uint8_t >( rgb.g * a ), static_cast< std::uint8_t >( rgb.b * a ), 255 };
				out[ n++ ] = draw_pass{ p.materials[ i ], rgb, k_first_order + 1 + i };
				continue;
			}
			out[ n++ ] = draw_pass{ p.materials[ i ], unpack( rgb.val, alpha ), k_first_order + 1 + i };
		}
		return n;
	}

} // namespace features::changer
