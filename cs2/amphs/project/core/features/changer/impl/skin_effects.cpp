#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/skin_effects_blades.hpp>
#include <core/features/changer/skin_effects_gun_outlines.hpp>
#include <core/features/changer/skin_effects_blade_attachments.hpp>
#include <core/features/changer/skin_effects_blade_spines.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>

namespace features::changer {

	namespace skin_fx_detail {

		// tools/skinfx/generate.py: arquivo = STYLES[estilo] x MODES[modo]
		constexpr const char* k_styles[ ]{ "glow", "flames", "electric", "sparks", "smoke", "stars", "aura", "rim", "plasma", "lightning", "neon", "pulse", "scan", "embers", "frost", "void", "rainbow", "inferno", "spikes" };
		constexpr const char* k_modes[ ]{ "blade", "muzzle" };
		static_assert( std::size( k_styles ) == skin_effects::k_style_count, "skinfx styles out of sync" );
		static_assert( std::size( k_modes ) == skin_effects::mode_count, "skinfx modes out of sync" );
		// m_precached = 2 x 32 bits, um por arquivo (estilo * modos + modo)
		static_assert( std::size( k_styles ) * skin_effects::mode_count <= 64, "skinfx precache mask too small" );

		constexpr int k_blade_first_cp{ 6 };
		constexpr int k_blade_points{ 24 };

		// true  = lamina presa PELO MOTOR: CP0 + CP6..53 ligados a um attachment do
		//         C_CS2HudModelWeapon (PATTACH_POINT_FOLLOW = 5) com matriz de offset local.
		//         O CParticleProperty resolve esses CPs no CNewParticleEffect::Update, chamado
		//         pelo CParticleMgr::UpdateNewEffects dentro do job "Async Simulate Particles"
		//         (CRenderGameSystem::OnClientPreOutputParallelWithServer) — depois dos ossos
		//         do frame, entao sem o atraso de 1 frame do caminho manual.
		// false = caminho antigo: place() escreve os CPs a mao no FSN (atrasa 1 frame).
		// Lamina sem attachment no proprio osso (navaja) ou modelo sem o attachment
		// (modelo custom) continua no manual automaticamente.
		constexpr bool k_engine_bound_blades{ true };
		// Mao esquerda (viewmodel espelhado): true = preso pelo motor com a matriz compensada
		// pelo callback canhoto do HUD weapon (attachment_offset); false = manual (com atraso).
		constexpr bool k_engine_bound_mirrored{ true };
		constexpr int k_pattach_point_follow{ 5 };
		// osso raiz "weapon" das facas stock: (0,0,0.5) no modelo, sem rotacao
		constexpr float k_knife_root[ 3 ]{ 0.0f, 0.0f, 0.5f };

		struct particle_transform
		{
			float px{}, py{}, pz{}, pw{};
			float qx{}, qy{}, qz{}, qw{ 1.0f };
		};
		static_assert( sizeof( particle_transform ) == 0x20 );

		// cache de ossos do CSkeletonInstance (mesmo layout do systems::bones::data)
		struct bone
		{
			math::vector3 position{};
			float scale{};
			float qx{}, qy{}, qz{}, qw{ 1.0f };
		};
		static_assert( sizeof( bone ) == 0x20 );

		// osso [index] do cache de ossos (em mundo) do skeleton da entidade
		[[nodiscard]] bool bone_at( std::uintptr_t entity, int index, bone& out )
		{
			const auto node = memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node ) return false;
			const auto state = node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash );
			const auto cache = memory::safe_read<std::uintptr_t>( state + 0x80 ).value_or( 0 );
			const auto count = memory::safe_read<int>( state + 0x8c ).value_or( 0 );
			// a contagem em +0x8c volta 0 no HUD weapon (v6 recusava tudo por isso): so
			// limita quando ela parece valida; os indices vem da tabela (max 4)
			if ( !cache || index < 0 || index > 64 || ( count > 0 && count < 512 && index >= count ) ) return false;
			const auto read = memory::safe_read<bone>( cache + static_cast< std::uintptr_t >( index ) * sizeof( bone ) );
			if ( !read ) return false;
			out = *read;
			const auto len = out.qx * out.qx + out.qy * out.qy + out.qz * out.qz + out.qw * out.qw;
			return len > 0.5f && len < 1.5f && ( out.position.x != 0.0f || out.position.y != 0.0f || out.position.z != 0.0f );
		}

		[[nodiscard]] bool root_bone( std::uintptr_t entity, bone& out ) { return bone_at( entity, 0, out ); }

		// v' = v + 2w (q x v) + 2 q x (q x v)
		[[nodiscard]] math::vector3 rotate( const bone& b, const float* v )
		{
			const float tx = 2.0f * ( b.qy * v[ 2 ] - b.qz * v[ 1 ] );
			const float ty = 2.0f * ( b.qz * v[ 0 ] - b.qx * v[ 2 ] );
			const float tz = 2.0f * ( b.qx * v[ 1 ] - b.qy * v[ 0 ] );
			return { v[ 0 ] + b.qw * tx + ( b.qy * tz - b.qz * ty ),
					 v[ 1 ] + b.qw * ty + ( b.qz * tx - b.qx * tz ),
					 v[ 2 ] + b.qw * tz + ( b.qx * ty - b.qy * tx ) };
		}

		// A escala do osso entra: com a mao trocada (canhoto) o viewmodel e espelhado e
		// o cache traz escala -1; ignorando ela o efeito saia pro lado oposto da lamina
		// (abaixo da mao).
		[[nodiscard]] math::vector3 local_to_world( const bone& b, const float* v )
		{
			const auto sc = ( std::fabs( b.scale ) > 0.01f && std::fabs( b.scale ) < 100.0f ) ? b.scale : 1.0f;
			const float scaled[ 3 ]{ v[ 0 ] * sc, v[ 1 ] * sc, v[ 2 ] * sc };
			const auto r = rotate( b, scaled );
			return { b.position.x + r.x, b.position.y + r.y, b.position.z + r.z };
		}

		[[nodiscard]] std::string path_of( int style, int mode )
		{
			return std::string{ "particles/embedded/skinfx_" } + k_styles[ style ] + "_" + k_modes[ mode ] + ".vpcf";
		}

		[[nodiscard]] std::uint64_t now_ms( )
		{
			return static_cast< std::uint64_t >( std::chrono::duration_cast< std::chrono::milliseconds >(
				std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( ) );
		}

		[[nodiscard]] std::uint64_t now_us( )
		{
			return static_cast< std::uint64_t >( std::chrono::duration_cast< std::chrono::microseconds >(
				std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( ) );
		}

		// knife trail (tools/skinfx/generate.py "knife trail"): CP5 = olho, CP6..13 = linha central
		constexpr int k_trail_eye_cp{ 5 };
		constexpr int k_trail_first_cp{ 6 };
		constexpr int k_trail_points{ skin_effect_blade_spines::k_points };
		static_assert( k_trail_points == 8, "knife trail CPs out of sync (generate.py TRAIL_POINTS)" );
		// ponta vista do olho acima disso (unidades/s) liga a emissao; segura um pouco depois de cair
		// (inspect/saque/ataque passam de 100; balanco do andar e respiracao ficam < 10)
		constexpr float k_trail_speed_on{ 35.0f };
		constexpr std::uint64_t k_trail_hold_us{ 60000 };
		// largura do vpcf autorada pra uma lamina de 9 u; CP4.x escala pela lamina de cada faca
		constexpr float k_trail_reference_length{ 9.0f };

		[[nodiscard]] std::string trail_path( int trail )
		{
			return std::string{ "particles/embedded/skinfx_trail_" } + skin_effects::k_trail_names[ trail ] + ".vpcf";
		}

		[[nodiscard]] std::uintptr_t particle_manager( )
		{
			return addresses::globals::particle_manager ? memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 ) : 0;
		}

		bool precache( const char* path )
		{
			const auto init_path_buffer = PATTERN( patterns::init_particle_path_buffer );
			const auto precache_resource = PATTERN( patterns::resource_system_precache );
			if ( !init_path_buffer || !precache_resource || !addresses::globals::resource_system )
			{
				return false;
			}

			struct buffer_string
			{
				std::uint32_t m_unknown1{};
				std::uint32_t m_unknown2{ 0xc00000c8 };

				union
				{
					std::uintptr_t m_str_ptr;
					std::uint8_t data[ 0xc8 ];
				};

				std::uintptr_t m_unknown3{};
				std::uintptr_t m_unknown4{};
			} buffer;

			memory::call<void>( init_path_buffer, &buffer, path );
			buffer.m_unknown4 = 'fcpv';
			memory::call<void>( precache_resource, addresses::globals::resource_system, &buffer, "" );
			return true;
		}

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

		// C_CS2HudModelWeapon (filho dos bracos) que esta mostrando ESTA arma.
		// O HUD e reciclado entre armas; o handle da arma do mundo fica em +0x520
		// (mesmo offset do weapon_models::hud_linked_weapon e do
		// cosmetics::invalidate_hud_keychain — andam juntos).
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

		// "weapons/models/ak47/weapon_rif_ak47.vmdl" -> "weapon_rif_ak47" (sem _ag2)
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

		[[nodiscard]] std::int16_t item_def( std::uintptr_t item_view )
		{
			return static_cast< std::int16_t >( memory::safe_read<std::uint16_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) ).value_or( 0 ) );
		}

		[[nodiscard]] std::int16_t weapon_def( std::uintptr_t weapon )
		{
			return item_def( weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash ) );
		}

		void set_cp( std::uintptr_t manager, std::uint32_t effect, int cp, const math::vector3& value )
		{
			memory::call<bool>( PATTERN( patterns::particle_set_control_point ), manager, effect, cp, &value, 0 );
		}

		void set_transform( std::uintptr_t manager, std::uint32_t effect, int cp, const math::vector3& origin, const bone& rotation )
		{
			particle_transform t{ origin.x, origin.y, origin.z, 0.0f, rotation.qx, rotation.qy, rotation.qz, rotation.qw };
			memory::call<bool>( PATTERN( patterns::particle_set_transform ), manager, effect, cp, &t, 0 );
		}

		// CParticleProperty::AddControlPoint (via particle_set_entity_binding):
		// (mgr, efeito, cp, entidade, tipo, nome do attachment, offset de origem
		// (FLT_MAX = nenhum), bool, matriz 3x4 local (null = identidade)).
		void bind( std::uintptr_t manager, std::uint32_t effect, int cp, std::uintptr_t entity, int type )
		{
			struct
			{
				std::intptr_t xy{ 0x7f7fffff7f7fffffll };
				int z{ 0x7f7fffff };
			} no_origin_offset;

			memory::call<bool>( PATTERN( patterns::particle_set_entity_binding ), manager, effect, cp, entity, type, nullptr, &no_origin_offset, 1, 0ll );
		}

		// matrix3x4_t do motor: linhas, coluna 3 = translacao (identidade do AddControlPoint:
		// [1 0 0 tx][0 1 0 ty][0 0 1 tz]). O AddControlPoint copia 3 x 16 bytes.
		struct alignas( 16 ) matrix3x4
		{
			float m[ 3 ][ 4 ]{};
		};
		static_assert( sizeof( matrix3x4 ) == 0x30 );

		// Como o motor monta o attachment (IDB 2026-10-03):
		//  1. sub_181772790: A = osso * (ta, Ra) -> pos = osso.pos + s*Rb*ta, escala = s (a do
		//     osso, -1 no espelhado), quat = qb*qa.
		//  2. Canhoto: o C_CS2HudModelWeapon registra em CSkeletonInstance+0x418 um callback por
		//     attachment (entidade+0x1320, vtable C_CS2HudModelWeapon@@6B@_4, slot 1 =
		//     sub_1810C7070, chamado de sub_180AA0B00). Com pawn canhoto ele faz
		//     escala = |escala| e quat = quat * Q(180,180,0) (= R*diag(1,-1,-1), giro de 180 no X)
		//     -> o frame vira rotacao propria, X do attachment invertido. Excecao:
		//     muzzle_flash/muzzle_flash2/shell_eject/0x6ec011ed usam Q(180,0,0) (= diag(-1,1,-1)).
		//     Facas (weapon_holster_center/stattrak/nametag) caem no Q(180,180,0).
		//  3. CP = A * M (sub_181745350): pos = A.pos + A.escala * R_A * M.t, quat = qA*qM.
		// Queremos CP = osso.pos + s*Rb*p (= skinning, local_to_world) com a orientacao qb:
		//  - sem callback (destro):   M = [Ra^T | Ra^T (p - ta)]        (s cancela: A.escala = s)
		//  - com callback (canhoto):  M = [F Ra^T | s * F Ra^T (p - ta)], F = rotacao do callback
		// s = sinal da escala do osso no cache na hora do bind. Com o callback ligado o resultado
		// DEPENDE de s; o osso vira -1 alguns frames depois do m_bLeftHanded (log: mirrored=true
		// scale=1.00 no bind) -> quem chama prende de novo quando o sinal muda (rebind_*).
		//
		// F (conferido no IDB 10-03, 2026-10-05 manha): sub_1810C7070 procura o INDICE do attachment
		// num hash set do HUD weapon (entidade+0x1360), preenchido por sub_1810C3FD0 com os hashes
		// MurmurHash2(0x31415926) de unk_18224DFC8 = muzzle_flash, muzzle_flash2, shell_eject,
		// shell_eject2. Achou -> AngleQuaternion(180,0,0) = diag(-1,1,-1); senao (weapon_holster_center,
		// stattrak, nametag = facas e contorno das armas) -> AngleQuaternion(180,180,0) = diag(1,-1,-1)
		// (sub_1817414B0 = AngleQuaternion padrao do Source, conferido). O CP point_follow le o
		// attachment do cache JA com o callback aplicado (CParticlesLibHost_Client vfunc +0x88 =
		// sub_180BA4EB0 caso 5 -> sub_18093F060 -> sub_180AAC200 -> sub_180AA0B00) e compoe
		// pos = A.pos + A.escala * R_A * M.t (sub_181745350). Callback ligado = pawn dono com
		// m_bLeftHanded (+0x1DB8, sub_1808D9100) e arma != C4.
		// A v19 trocou as facas pra diag(-1,1,-1): o contorno saia ESPELHADO no eixo X do osso (Talon
		// com a curva pro lado oposto, print 08:35). O "Talon do outro lado" que motivou a v19 era o
		// sinal velho do osso no bind (simulacao: tools/skinfx/night/lefthand_sim.py).
		[[nodiscard]] bool left_flip_is_muzzle( const char* name )
		{
			const std::string_view n{ name ? name : "" };
			return n == "muzzle_flash" || n == "muzzle_flash2" || n == "shell_eject" || n == "shell_eject2";
		}

		// log: frame do CP0 dos efeitos de cano (bind_gun/place_gun). "mirror" = canhoto com o osso
		// ja espelhado -> Rb*diag(-1,1,-1) (velocidade +Z pra cima da arma visivel); "bone" = Rb.
		[[nodiscard]] const char* muzzle_cp0_frame( bool mirrored, float sign, int gun_area )
		{
			if ( gun_area != 0 && gun_area != 2 ) return "-";
			return mirrored && sign < 0.0f ? "mirror" : "bone";
		}

		[[nodiscard]] matrix3x4 attachment_offset( const skin_effect_blade_attachments::attachment& a, const float* p,
			bool left_handed = false, float bone_scale_sign = 1.0f )
		{
			const float x = a.rotation[ 0 ], y = a.rotation[ 1 ], z = a.rotation[ 2 ], w = a.rotation[ 3 ];
			// coluna j = eixo j do attachment no espaco do osso (mesma convencao do vmdl_rig.quat_mat)
			const float r[ 3 ][ 3 ]{
				{ 1.0f - 2.0f * ( y * y + z * z ), 2.0f * ( x * y - z * w ), 2.0f * ( x * z + y * w ) },
				{ 2.0f * ( x * y + z * w ), 1.0f - 2.0f * ( x * x + z * z ), 2.0f * ( y * z - x * w ) },
				{ 2.0f * ( x * z - y * w ), 2.0f * ( y * z + x * w ), 1.0f - 2.0f * ( x * x + y * y ) } };
			const float d[ 3 ]{ p[ 0 ] - a.offset[ 0 ], p[ 1 ] - a.offset[ 1 ], p[ 2 ] - a.offset[ 2 ] };

			// F do callback canhoto: linha i de (F Ra^T) = f[i] * linha i de Ra^T (ver acima)
			float f[ 3 ]{ 1.0f, 1.0f, 1.0f };
			if ( left_handed )
			{
				if ( left_flip_is_muzzle( a.name ) ) { f[ 0 ] = -1.0f; f[ 2 ] = -1.0f; }
				else { f[ 1 ] = -1.0f; f[ 2 ] = -1.0f; }
			}
			const auto t_scale = left_handed ? ( bone_scale_sign < 0.0f ? -1.0f : 1.0f ) : 1.0f;

			matrix3x4 out{};
			for ( auto i = 0; i < 3; ++i )
			{
				for ( auto j = 0; j < 3; ++j ) out.m[ i ][ j ] = f[ i ] * r[ j ][ i ];
				out.m[ i ][ 3 ] = t_scale * f[ i ] * ( r[ 0 ][ i ] * d[ 0 ] + r[ 1 ][ i ] * d[ 1 ] + r[ 2 ][ i ] * d[ 2 ] );
			}
			return out;
		}

		// O modelo do HUD weapon tem o attachment? (modelo custom pode nao ter; o
		// AddControlPoint nao avisa: troca pra ABSORIGIN_FOLLOW = particula no olho)
		[[nodiscard]] bool has_attachment( std::uintptr_t entity, const char* name )
		{
			const auto find = PATTERN( patterns::particle_find_attachment );
			if ( !find || !entity || !name ) return false;
			// a funcao le [entidade+m_pGameSceneNode] e chama vfunc nele sem checar
			if ( !memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 ) ) return false;
			std::uint8_t found{};
			memory::call<std::uint8_t*>( find, entity, &found, name );
			return found != 0;
		}

		// CP ligado ao attachment com offset local. a8 = 0: sem isso o motor pode trocar a
		// entidade por um filho que tenha o mesmo nome de attachment (CGameParticleManager vfunc 80).
		[[nodiscard]] bool bind_attachment( std::uintptr_t manager, std::uint32_t effect, int cp, std::uintptr_t entity, const char* name, const matrix3x4& offset )
		{
			struct
			{
				std::intptr_t xy{ 0x7f7fffff7f7fffffll };
				int z{ 0x7f7fffff };
			} no_origin_offset;

			return memory::call<bool>( PATTERN( patterns::particle_set_entity_binding ), manager, effect, cp, entity, k_pattach_point_follow,
				name, &no_origin_offset, 0, &offset );
		}

		// CP0 (ancora do PositionLock = origem do osso da lamina) + contorno + preenchimento.
		// left_handed = callback canhoto do HUD weapon ativo (pawn canhoto); bone_scale_sign = sinal
		// da escala do osso da lamina no cache (ver attachment_offset).
		[[nodiscard]] bool bind_blade( std::uintptr_t manager, std::uint32_t effect, std::uintptr_t entity,
			const skin_effect_blades::blade& data, const skin_effect_blade_attachments::attachment& a,
			bool left_handed, float bone_scale_sign )
		{
			constexpr float k_origin[ 3 ]{};
			auto ok = bind_attachment( manager, effect, 0, entity, a.name, attachment_offset( a, k_origin, left_handed, bone_scale_sign ) );
			for ( auto i = 0; i < k_blade_points; ++i )
			{
				ok = bind_attachment( manager, effect, k_blade_first_cp + i, entity, a.name,
					attachment_offset( a, data.outline[ i ], left_handed, bone_scale_sign ) ) && ok;
				ok = bind_attachment( manager, effect, k_blade_first_cp + k_blade_points + i, entity, a.name,
					attachment_offset( a, data.fill[ i ], left_handed, bone_scale_sign ) ) && ok;
			}
			return ok;
		}


		// inversa do local_to_world (mesma escala): ponto em mundo -> espaco do osso
		[[nodiscard]] math::vector3 world_to_local( const bone& b, const math::vector3& world )
		{
			const auto sc = ( std::fabs( b.scale ) > 0.01f && std::fabs( b.scale ) < 100.0f ) ? b.scale : 1.0f;
			bone conj = b;
			conj.qx = -b.qx;
			conj.qy = -b.qy;
			conj.qz = -b.qz;
			const float d[ 3 ]{ world.x - b.position.x, world.y - b.position.y, world.z - b.position.z };
			const auto r = rotate( conj, d );
			return { r.x / sc, r.y / sc, r.z / sc };
		}

		// "Portador": lamina cujo osso nao tem attachment (navaja: a pose de referencia tem a
		// lamina DOBRADA no cabo, entao os pontos tem que seguir o osso 'blade'). Prende no
		// attachment do osso do cabo, com cada ponto levado pra la pela pose ATUAL
		// lamina->cabo (cache de ossos). Quando a lamina mexe (saque), quem chama prende de novo.
		[[nodiscard]] bool bind_blade_carried( std::uintptr_t manager, std::uint32_t effect, std::uintptr_t entity,
			const skin_effect_blades::blade& data, const skin_effect_blade_attachments::attachment& a,
			const bone& blade_bone, const bone& carrier_bone, bool left_handed, float carrier_sign )
		{
			auto carried = [ & ]( const float* p ) -> math::vector3 { return world_to_local( carrier_bone, local_to_world( blade_bone, p ) ); };
			auto offset = [ & ]( const math::vector3& v ) { const float q[ 3 ]{ v.x, v.y, v.z }; return attachment_offset( a, q, left_handed, carrier_sign ); };

			constexpr float k_origin[ 3 ]{};
			auto ok = bind_attachment( manager, effect, 0, entity, a.name, offset( carried( k_origin ) ) );
			for ( auto i = 0; i < k_blade_points; ++i )
			{
				ok = bind_attachment( manager, effect, k_blade_first_cp + i, entity, a.name, offset( carried( data.outline[ i ] ) ) ) && ok;
				ok = bind_attachment( manager, effect, k_blade_first_cp + k_blade_points + i, entity, a.name, offset( carried( data.fill[ i ] ) ) ) && ok;
			}
			return ok;
		}

		// knife trail: CP6..13 = linha central da lamina, presos pelo motor no mesmo attachment / matriz
		// do contorno (segue toda animacao da faca, sem atraso; canhoto pela mesma conta)
		[[nodiscard]] bool bind_spine( std::uintptr_t manager, std::uint32_t effect, std::uintptr_t entity,
			const skin_effect_blade_spines::spine& data, const skin_effect_blade_attachments::attachment& a,
			bool left_handed, float bone_scale_sign )
		{
			auto ok{ true };
			for ( auto i = 0; i < k_trail_points; ++i )
			{
				ok = bind_attachment( manager, effect, k_trail_first_cp + i, entity, a.name,
					attachment_offset( a, data.points[ i ], left_handed, bone_scale_sign ) ) && ok;
			}
			return ok;
		}

		// portador (navaja): mesmos pontos levados pela pose atual lamina->cabo (bind_blade_carried)
		[[nodiscard]] bool bind_spine_carried( std::uintptr_t manager, std::uint32_t effect, std::uintptr_t entity,
			const skin_effect_blade_spines::spine& data, const skin_effect_blade_attachments::attachment& a,
			const bone& blade_bone, const bone& carrier_bone, bool left_handed, float carrier_sign )
		{
			auto ok{ true };
			for ( auto i = 0; i < k_trail_points; ++i )
			{
				const auto v = world_to_local( carrier_bone, local_to_world( blade_bone, data.points[ i ] ) );
				const float q[ 3 ]{ v.x, v.y, v.z };
				ok = bind_attachment( manager, effect, k_trail_first_cp + i, entity, a.name, attachment_offset( a, q, left_handed, carrier_sign ) ) && ok;
			}
			return ok;
		}

		void destroy( std::uintptr_t manager, std::uint32_t& effect )
		{
			if ( effect == 0xffffffffu ) return;
			if ( manager ) memory::call<void>( PATTERN( patterns::particle_destroy_effect ), manager, effect, true, true );
			effect = 0xffffffffu;
		}

	} // namespace skin_fx_detail

	void skin_effects::release( slot& s, std::uintptr_t manager )
	{
		for ( auto i = 0; i < 2; ++i )
		{
			skin_fx_detail::destroy( manager, s.main[ i ] );
			skin_fx_detail::destroy( manager, s.glow_layer[ i ] );
			skin_fx_detail::destroy( manager, s.trail[ i ] );
		}
		for ( auto& g : s.gun ) skin_fx_detail::destroy( manager, g.handle );
		const auto retry = s.retry_ms;
		s = slot{};
		s.retry_ms = retry;
	}

	void skin_effects::on_level_shutdown( )
	{
		// O manager leva os efeitos junto com o mapa: so esquecer os handles.
		this->m_weapon = slot{};
		this->m_precached[ 0 ] = this->m_precached[ 1 ] = 0;
		this->m_precached_trail = 0;
	}

	// A entidade C_CS2HudModelWeapon fica NO OLHO (log: abs == eye); a arma e
	// desenhada pelos ossos (bonemerge nos bracos). Por que as tentativas antigas de
	// prender falharam (resolvedor dos CPs = CParticlesLibHost_Client vfunc 136):
	//  - tipo 1/3 (absorigin/customorigin_follow): transform do NO da entidade = olho;
	//  - tipo 9 (rootbone_follow): IGNORA a matriz de offset local -> tudo no osso raiz;
	//  - tipo 5 com attachment que o modelo nao tem ("muzzle_flash" em faca): o
	//    AddControlPoint troca calado pra tipo 1 -> olho.
	// O caminho bom (tipo 5 + attachment do osso da lamina + offset) esta em update_slot
	// (k_engine_bound_blades). Aqui fica o manual: CPs postos a mao, todo frame, pelo
	// cache de ossos do HUD weapon: CP0 = origem do modelo (malha do CreateOnModel +
	// ancora do PositionLock), CP1 = cano, CP6..53 = lamina. Atrasa 1 frame.
	void skin_effects::place( const slot& s, std::uintptr_t manager )
	{
		using namespace skin_fx_detail;

		if ( !s.is_weapon || !s.target ) return;

		// armas: cano/contorno presos pelo motor; place_gun so cobre o que ficou no manual
		if ( s.is_gun )
		{
			this->place_gun( s, manager );
			return;
		}

		bone root{};
		if ( !root_bone( s.target, root ) ) return;

		if ( s.mode == blade )
		{
			// lamina: osso onde ela esta presa (weapon_offset; "blade" nas dobraveis;
			// weapon_r/weapon_l nas shadow daggers, cujo osso raiz fica parado no olho).
			// Vira tambem a ancora do PositionLock (CP0), pra particula seguir a lamina.
			// CP6..29 = contorno em ordem, CP30..53 = pontos sobre a lamina.
			for ( auto b = 0; b < s.blade_count; ++b )
			{
				// presa pelo motor (attachment): mexer aqui so reescreveria o CP com o osso velho
				if ( s.bound[ b ] ) continue;

				bone blade_bone{};
				const auto* data = s.blades[ b ];
				if ( !data || !bone_at( s.target, data->bone, blade_bone ) ) continue;

				for ( const auto effect : { s.main[ b ], s.glow_layer[ b ] } )
				{
					if ( effect == k_invalid ) continue;
					set_transform( manager, effect, 0, blade_bone.position, blade_bone );
					for ( auto i = 0; i < k_blade_points; ++i )
					{
						set_cp( manager, effect, k_blade_first_cp + i, local_to_world( blade_bone, data->outline[ i ] ) );
						set_cp( manager, effect, k_blade_first_cp + k_blade_points + i, local_to_world( blade_bone, data->fill[ i ] ) );
					}
				}
				if ( s.trail[ b ] != k_invalid && s.spines[ b ] )
				{
					for ( auto i = 0; i < k_trail_points; ++i )
					{
						set_cp( manager, s.trail[ b ], k_trail_first_cp + i, local_to_world( blade_bone, s.spines[ b ]->points[ i ] ) );
					}
				}
			}
			return;
		}

		// origem do modelo = raiz no mundo - R * (raiz no modelo); raiz sem rotacao no modelo
		const float back[ 3 ]{ -s.root_in_model[ 0 ], -s.root_in_model[ 1 ], -s.root_in_model[ 2 ] };
		const auto model_origin = local_to_world( root, back );

		for ( const auto effect : { s.main[ 0 ], s.glow_layer[ 0 ] } )
		{
			if ( effect == k_invalid ) continue;
			set_transform( manager, effect, 0, model_origin, root );
			if ( s.muzzle )
			{
				set_transform( manager, effect, 1, local_to_world( root, s.muzzle ), root );
			}
		}
	}

	// Lamina presa pelo motor: CP0 + CP6..53 no attachment do proprio osso da lamina (ou, sem
	// attachment nele = navaja, no portador weapon_holster_center do cabo). Usa so o slot: chamado na
	// criacao e de novo quando o sinal da escala do osso muda no canhoto.
	void skin_effects::bind_knife( slot& s, std::uintptr_t manager )
	{
		using namespace skin_fx_detail;

		for ( auto b = 0; b < 2; ++b )
		{
			s.bound[ b ] = false;
			s.carrier[ b ] = nullptr;
			s.bound_sign[ b ] = 0.0f;
		}

		const auto sets = std::min( s.blade_count, 2 );
		for ( auto b = 0; b < sets; ++b )
		{
			const auto* data = s.blades[ b ];
			if ( !data ) continue;
			if ( s.mirrored && !k_engine_bound_mirrored ) continue;
			const auto* att = skin_effect_blade_attachments::find( s.def, data->bone );

			// sem attachment no osso da lamina: portador no osso do cabo (weapon_offset)
			if ( !att )
			{
				const auto* carrier = skin_effect_blade_attachments::find( s.def, 1 );
				bone blade_now{}, carrier_now{};
				if ( !carrier || !has_attachment( s.target, carrier->name ) || !bone_at( s.target, data->bone, blade_now )
					|| !bone_at( s.target, carrier->bone, carrier_now ) )
				{
					continue;
				}

				const auto csign = carrier_now.scale < 0.0f ? -1.0f : 1.0f;
				auto all{ true };
				for ( const auto effect : { s.main[ b ], s.glow_layer[ b ] } )
				{
					if ( effect != k_invalid ) all = bind_blade_carried( manager, effect, s.target, *data, *carrier, blade_now, carrier_now, s.mirrored, csign ) && all;
				}
				if ( s.trail[ b ] != k_invalid && s.spines[ b ] )
				{
					all = bind_spine_carried( manager, s.trail[ b ], s.target, *s.spines[ b ], *carrier, blade_now, carrier_now, s.mirrored, csign ) && all;
				}
				s.bound[ b ] = all;
				s.carrier[ b ] = carrier;
				s.carried_sig[ b ] = world_to_local( carrier_now, local_to_world( blade_now, data->outline[ 0 ] ) );
				s.bound_sign[ b ] = csign;
				continue;
			}

			if ( !has_attachment( s.target, att->name ) ) continue;

			// sinal da escala DESTE osso (o weapon_r das shadow daggers nem sempre segue a mao);
			// "mirrored" = pawn canhoto = callback do HUD weapon ligado
			bone blade_bone{};
			if ( !bone_at( s.target, data->bone, blade_bone ) && s.mirrored ) continue;
			const auto sign = blade_bone.scale < 0.0f ? -1.0f : 1.0f;

			auto all{ true };
			for ( const auto effect : { s.main[ b ], s.glow_layer[ b ] } )
			{
				if ( effect != k_invalid ) all = bind_blade( manager, effect, s.target, *data, *att, s.mirrored, sign ) && all;
			}
			if ( s.trail[ b ] != k_invalid && s.spines[ b ] )
			{
				all = bind_spine( manager, s.trail[ b ], s.target, *s.spines[ b ], *att, s.mirrored, sign ) && all;
			}
			s.bound[ b ] = all;
			s.bound_sign[ b ] = sign;
		}
	}

	void skin_effects::update_slot( slot& s, const want& w, std::uintptr_t manager )
	{
		using namespace skin_fx_detail;

		if ( !w.target || ( w.style < 0 && !w.glow && w.trail < 0 ) )
		{
			if ( s.target ) this->release( s, manager );
			return;
		}

		// armas: caminho proprio (cano / contorno / os dois), facas seguem abaixo intocadas
		if ( w.is_gun )
		{
			this->update_gun( s, w, manager );
			return;
		}
		if ( s.is_gun ) this->release( s, manager );

		// Mao trocada (canhoto): o viewmodel e espelhado e o osso da lamina inverte o
		// sinal da escala. Preso pelo motor com a matriz de destro = efeito solto no ar: com
		// pawn canhoto o HUD weapon reescreve cada attachment (escala |s|, quat * Q(180,180,0)),
		// entao a matriz e compensada (attachment_offset, k_engine_bound_mirrored); com o
		// switch desligado o espelhado volta pro manual. O sinal "normal" nao e sempre +1:
		// a adaga direita das shadow daggers (weapon_r) ja vem -1 na mao direita (log),
		// e tratar isso como espelho jogava a mao direita pro manual (com atraso).
		auto mirrored{ false };
		if ( w.mode == blade && w.blade_count )
		{
			bone mb{};
			const auto natural_negative = w.def == 516 && w.blades[ 0 ]->bone == 4; // push weapon_r
			const auto by_scale = bone_at( w.target, w.blades[ 0 ]->bone, mb ) && ( ( mb.scale < 0.0f ) != natural_negative );
			// Fonte da verdade = o proprio pawn (C_CSPlayerPawn::m_bLeftHanded, e o que o
			// callback do HUD weapon consulta). Adivinhar pela escala errava nas shadow
			// daggers (o sinal do weapon_r nao segue a mao). Sem o campo: cai na escala.
			mirrored = w.left_handed_known ? w.left_handed : by_scale;
		}

		if ( w.target != s.target || w.source != s.source || w.def != s.def || w.style != s.style || w.glow != s.glow || w.mode != s.mode
			|| mirrored != s.mirrored || w.trail != s.trail_style )
		{
			const auto now = now_ms( );
			if ( s.target ) this->release( s, manager );
			if ( now < s.retry_ms ) return;

			auto create = [ & ]( int style ) -> std::uint32_t
			{
				const auto index = style * mode_count + w.mode;
				const auto path = path_of( style, w.mode );
				auto& mask = this->m_precached[ index / 32 ];
				if ( !( mask & ( 1u << ( index % 32 ) ) ) )
				{
					if ( !precache( path.c_str( ) ) ) return k_invalid;
					mask |= 1u << ( index % 32 );
				}

				auto effect{ k_invalid };
				memory::call<int*>( PATTERN( patterns::particle_create_effect ), manager, &effect, path.c_str( ), 8, 0ll, 0ll, 0ll, 0 );
				if ( effect == k_invalid ) return k_invalid;

				// CP0 ligado a entidade: o CreateOnModel tira o MODELO dela. Arma = tipo 2
				// (custom origin: a posicao vem do place()); bracos = tipo 1 (o modelo
				// dos bracos e autorado relativo ao olho, onde a entidade esta).
				bind( manager, effect, 0, w.target, w.is_weapon ? 2 : 1 );
				return effect;
			};

			// knife trail: efeito proprio; CP0 e CP5 (ancora do PositionLock) no OLHO = tipo 1
			// (absorigin_follow) no HUD weapon, que fica no olho com a rotacao da camera. A particula
			// nasce na lamina (CP6..13, bind_knife) e fica parada em relacao a camera.
			auto create_trail = [ & ]( int trail ) -> std::uint32_t
			{
				const auto path = trail_path( trail );
				if ( !( this->m_precached_trail & ( 1u << trail ) ) )
				{
					if ( !precache( path.c_str( ) ) ) return k_invalid;
					this->m_precached_trail |= 1u << trail;
				}

				auto effect{ k_invalid };
				memory::call<int*>( PATTERN( patterns::particle_create_effect ), manager, &effect, path.c_str( ), 8, 0ll, 0ll, 0ll, 0 );
				if ( effect == k_invalid ) return k_invalid;
				bind( manager, effect, 0, w.target, 1 );
				bind( manager, effect, k_trail_eye_cp, w.target, 1 );
				return effect;
			};

			// um par de efeitos por lamina (shadow daggers: as duas adagas)
			const auto sets = w.mode == blade ? w.blade_count : 1;
			auto ok{ true };
			for ( auto i = 0; i < sets; ++i )
			{
				s.main[ i ] = w.style >= 0 ? create( w.style ) : k_invalid;
				s.glow_layer[ i ] = w.glow ? create( k_glow_style ) : k_invalid;
				const auto want_trail = w.trail >= 0 && w.mode == blade && w.spines[ i ];
				s.trail[ i ] = want_trail ? create_trail( w.trail ) : k_invalid;
				ok = ok && ( w.style < 0 || s.main[ i ] != k_invalid ) && ( !w.glow || s.glow_layer[ i ] != k_invalid )
					&& ( !want_trail || s.trail[ i ] != k_invalid );
			}

			// Lamina presa pelo motor: CP0 + CP6..53 no attachment do proprio osso da lamina.
			// O DONO do efeito continua o pawn local (criado sem dono: efeito de viewmodel
			// cai no CParticleProperty do pawn). NAO passar o HUD weapon como dono no
			// particle_create_effect: efeito de viewmodel so desenha se o dono estiver na lista
			// de pawns de visao do CParticleMgr (CNewParticleEffect::Update) -> sumiria.
			if ( !ok )
			{
				logging::console::print( xs( "[skin fx] def={} style={} create FAILED (retry 1s)\n" ), w.def, w.style );
				this->release( s, manager );
				s.retry_ms = now + 1000;
				return;
			}

			s.target = w.target;
			s.source = w.source;
			s.def = w.def;
			s.style = w.style;
			s.glow = w.glow;
			s.mode = w.mode;
			s.is_weapon = w.is_weapon;
			s.trail_style = w.trail;
			std::copy_n( w.spines, 2, s.spines );
			s.tip_eye_ok[ 0 ] = s.tip_eye_ok[ 1 ] = false;
			s.tip_us = 0;
			std::copy_n( w.blades, 2, s.blades );
			s.blade_count = w.blade_count;
			s.mirrored = mirrored;
			s.muzzle = w.muzzle;
			std::copy_n( w.root_in_model, 3, s.root_in_model );
			if ( k_engine_bound_blades && w.mode == blade ) this->bind_knife( s, manager );

			bone root{};
			const auto has_root = root_bone( w.target, root );
			bone bb{};
			const auto first_bone = w.blade_count ? w.blades[ 0 ]->bone : -1;
			const auto has_bb = w.blade_count && bone_at( w.target, first_bone, bb );
			const auto* att0 = s.carrier[ 0 ] ? s.carrier[ 0 ] : ( w.blade_count ? skin_effect_blade_attachments::find( w.def, first_bone ) : nullptr );
			logging::console::print( xs( "[skin fx] def={} style={} glow={} mode={} model={} blade={} muzzle={} root_ok={} root=({:.1f} {:.1f} {:.1f}) blade_bone={} bone_ok={} at=({:.1f} {:.1f} {:.1f}) scale={:.2f} eye=({:.1f} {:.1f} {:.1f}) bound={}/{} att={} carried={} hand={} mirrored={} lefthanded_field={} sign={:.0f}/{:.0f} flip={} ok={}\n" ),
				w.def, w.style, w.glow, k_modes[ w.mode ], w.model, w.blade_count, w.gun_count, has_root,
				root.position.x, root.position.y, root.position.z, first_bone, has_bb, bb.position.x, bb.position.y, bb.position.z, bb.scale, w.eye.x, w.eye.y, w.eye.z,
				s.bound[ 0 ], s.bound[ 1 ], att0 ? att0->name : "-", s.carrier[ 0 ] != nullptr, mirrored ? "L" : "R", mirrored, w.left_handed_known ? ( w.left_handed ? 1 : 0 ) : -1,
				s.bound_sign[ 0 ], s.bound_sign[ 1 ], !mirrored ? "none" : ( att0 && left_flip_is_muzzle( att0->name ) ) ? "diag(-1,1,-1)" : "diag(1,-1,-1)", ok );

			if ( s.trail_style >= 0 )
			{
				// CP5 do trail = no do HUD weapon (tipo 1): a rotacao dele tem que ser a da camera,
				// senao o rastro gira junto com o mouse. node_ang x eye_ang confirma em jogo.
				math::vector3 node_ang{};
				if ( const auto node = memory::safe_read<std::uintptr_t>( w.target + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 ) )
				{
					node_ang = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_angAbsRotation"_hash ) ).value_or( math::vector3{} );
				}
				logging::console::print( xs( "[skin trail] def={} trail={} effects={}/{} spines={}/{} len={:.1f} node_ang=({:.1f} {:.1f} {:.1f}) eye_ang=({:.1f} {:.1f} {:.1f})\n" ),
					w.def, k_trail_names[ s.trail_style ], s.trail[ 0 ] != k_invalid, s.trail[ 1 ] != k_invalid, s.spines[ 0 ] != nullptr, s.spines[ 1 ] != nullptr,
					s.spines[ 0 ] ? s.spines[ 0 ]->length : 0.0f, node_ang.x, node_ang.y, node_ang.z, w.eye_angles.x, w.eye_angles.y, w.eye_angles.z );
			}
		}

		// cor/tamanho/densidade ao vivo (o editor mexe enquanto o efeito roda)
		const math::vector3 color{
			static_cast< float >( w.color & 0xff ),
			static_cast< float >( ( w.color >> 8 ) & 0xff ),
			static_cast< float >( ( w.color >> 16 ) & 0xff ) };
		const math::vector3 density{ std::clamp( w.density, 0.1f, 4.0f ), 0.0f, 0.0f };
		const math::vector3 size{ std::clamp( w.size, 0.25f, 3.0f ), 0.0f, 0.0f };

		for ( const auto effect : { s.main[ 0 ], s.glow_layer[ 0 ], s.main[ 1 ], s.glow_layer[ 1 ] } )
		{
			if ( effect == k_invalid ) continue;
			set_cp( manager, effect, 2, color );
			set_cp( manager, effect, 3, density );
			set_cp( manager, effect, 4, size );
		}
		this->update_trail_cps( s, w, manager );

		// canhoto: a matriz depende do sinal da escala do osso, que vira alguns frames DEPOIS do
		// m_bLeftHanded (o efeito e criado com o sinal velho). Mudou o sinal -> prende de novo.
		if ( s.mode == blade && s.mirrored && k_engine_bound_blades )
		{
			for ( auto b = 0; b < s.blade_count && b < 2; ++b )
			{
				if ( !s.bound[ b ] || !s.blades[ b ] ) continue;
				bone fb{};
				const auto frame_bone = s.carrier[ b ] ? s.carrier[ b ]->bone : s.blades[ b ]->bone;
				if ( !bone_at( s.target, frame_bone, fb ) ) continue;
				const auto sign = fb.scale < 0.0f ? -1.0f : 1.0f;
				if ( sign == s.bound_sign[ b ] ) continue;
				logging::console::print( xs( "[skin fx] rebind def={} blade={} hand=L sign {:.0f} -> {:.0f}\n" ), s.def, b, s.bound_sign[ b ], sign );
				this->bind_knife( s, manager );
				break;
			}
		}

		// portador (navaja): a lamina mexeu em relacao ao cabo (saque/inspect)? prende de novo
		for ( auto b = 0; b < 2 && s.mode == blade; ++b )
		{
			const auto* carrier = s.carrier[ b ];
			const auto* data = s.blades[ b ];
			if ( !carrier || !data || !s.bound[ b ] ) continue;

			bone blade_now{}, carrier_now{};
			if ( !bone_at( s.target, data->bone, blade_now ) || !bone_at( s.target, carrier->bone, carrier_now ) ) continue;
			const auto sig = world_to_local( carrier_now, local_to_world( blade_now, data->outline[ 0 ] ) );
			const auto dx = sig.x - s.carried_sig[ b ].x, dy = sig.y - s.carried_sig[ b ].y, dz = sig.z - s.carried_sig[ b ].z;
			if ( dx * dx + dy * dy + dz * dz < 0.02f * 0.02f ) continue;

			const auto csign = carrier_now.scale < 0.0f ? -1.0f : 1.0f;
			for ( const auto effect : { s.main[ b ], s.glow_layer[ b ] } )
			{
				if ( effect != k_invalid ) (void)bind_blade_carried( manager, effect, s.target, *data, *carrier, blade_now, carrier_now, s.mirrored, csign );
			}
			if ( s.trail[ b ] != k_invalid && s.spines[ b ] )
			{
				(void)bind_spine_carried( manager, s.trail[ b ], s.target, *s.spines[ b ], *carrier, blade_now, carrier_now, s.mirrored, csign );
			}
			s.carried_sig[ b ] = sig;
			s.bound_sign[ b ] = csign;
		}

		this->place( s, manager );
	}

	// Knife trail, todo frame: cor, largura (pela lamina de cada faca), vida (comprimento do rastro) e o
	// gate da emissao. Gate = velocidade da PONTA vista do olho (no do HUD weapon: posicao do olho,
	// rotacao da camera): girar o mouse ou andar nao solta rastro, so a faca mexendo na mao (saque,
	// inspect, ataque, flips). Parado = 0: sem isso a corda empilha particulas no mesmo ponto.
	void skin_effects::update_trail_cps( slot& s, const want& w, std::uintptr_t manager )
	{
		using namespace skin_fx_detail;

		if ( s.trail[ 0 ] == k_invalid && s.trail[ 1 ] == k_invalid ) return;

		bone eye{};
		eye.scale = 1.0f;
		auto eye_ok{ false };
		if ( const auto node = memory::safe_read<std::uintptr_t>( s.target + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 ) )
		{
			const auto origin = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
			const auto angles = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_angAbsRotation"_hash ) );
			if ( origin && angles )
			{
				const auto q = math::quaternion::from_euler( *angles );
				eye.position = *origin;
				eye.qx = q.x;
				eye.qy = q.y;
				eye.qz = q.z;
				eye.qw = q.w;
				eye_ok = true;
			}
		}

		const auto now = now_us( );
		const auto dt = s.tip_us ? static_cast< float >( now - s.tip_us ) * 1e-6f : 0.0f;
		s.tip_us = now;

		const math::vector3 color{
			static_cast< float >( w.trail_color & 0xff ),
			static_cast< float >( ( w.trail_color >> 8 ) & 0xff ),
			static_cast< float >( ( w.trail_color >> 16 ) & 0xff ) };
		const auto life = std::clamp( w.trail_length, 0.05f, 1.0f );

		for ( auto b = 0; b < 2; ++b )
		{
			const auto effect = s.trail[ b ];
			const auto* spine = s.spines[ b ];
			if ( effect == k_invalid || !spine ) continue;

			auto moving{ !eye_ok }; // sem o no: emite sempre (melhor rastro parado que nenhum)
			bone blade_bone{};
			if ( eye_ok && bone_at( s.target, spine->bone, blade_bone ) )
			{
				const auto tip = world_to_local( eye, local_to_world( blade_bone, spine->points[ k_trail_points - 1 ] ) );
				if ( s.tip_eye_ok[ b ] && dt > 0.0005f && dt < 0.25f )
				{
					const auto dx = tip.x - s.tip_eye[ b ].x, dy = tip.y - s.tip_eye[ b ].y, dz = tip.z - s.tip_eye[ b ].z;
					if ( std::sqrt( dx * dx + dy * dy + dz * dz ) / dt > k_trail_speed_on ) s.trail_hold_us[ b ] = now + k_trail_hold_us;
				}
				s.tip_eye[ b ] = tip;
				s.tip_eye_ok[ b ] = true;
			}
			moving = moving || now < s.trail_hold_us[ b ];

			const auto width = std::clamp( w.trail_width, 0.25f, 3.0f ) * std::clamp( spine->length / k_trail_reference_length, 0.35f, 1.5f );
			set_cp( manager, effect, 2, color );
			set_cp( manager, effect, 3, math::vector3{ moving ? 1.0f : 0.0f, life, 0.0f } );
			set_cp( manager, effect, 4, math::vector3{ width, 0.0f, 0.0f } );
		}
	}

	// ── armas ──────────────────────────────────────────────────────────────────
	// Cano e contorno presos PELO MOTOR como as facas (PATTACH_POINT_FOLLOW num attachment do
	// osso da arma + matriz de offset local): o CParticleProperty recompoe os CPs na simulacao,
	// sem o atraso de 1 frame do caminho manual antigo (que ainda lia o osso RAIZ: no inspect /
	// saque o weapon_offset anda em relacao a raiz e o cano saia do lugar).
	//  - cano: CP0 = origem do osso da arma (pelo portador), CP1 = attachment do cano com offset
	//    identidade (posicao = a do attachment; o canhoto nao muda a posicao);
	//  - contorno: vpcf do modo blade; CP0 = origem do osso, CP6..29 = contorno (24, em ordem),
	//    CP30..53 = meio de cada segmento do contorno. Estilos de sprite que so nascem no contorno
	//    ganham um 2o efeito com os dois conjuntos trocados (gun_contour_b): 48 pontos na arma
	//    (a arma e 3-8x uma lamina; com 24 ficava pontilhado). Ropes (aura e afins) nao: um laco so.
	std::uint32_t skin_effects::create_effect( int style, int mode, std::uintptr_t target, std::uintptr_t manager )
	{
		using namespace skin_fx_detail;
		const auto index = style * mode_count + mode;
		const auto path = path_of( style, mode );
		auto& mask = this->m_precached[ ( index / 32 ) % 2 ];
		if ( !( mask & ( 1u << ( index % 32 ) ) ) )
		{
			if ( !precache( path.c_str( ) ) ) return k_invalid;
			mask |= 1u << ( index % 32 );
		}

		auto effect{ k_invalid };
		memory::call<int*>( PATTERN( patterns::particle_create_effect ), manager, &effect, path.c_str( ), 8, 0ll, 0ll, 0ll, 0 );
		if ( effect == k_invalid ) return k_invalid;
		bind( manager, effect, 0, target, 2 ); // mesmo comeco das facas: o CP0 e trocado pelo attachment logo depois
		return effect;
	}

	// Prende no motor os efeitos de arma do slot: portador (weapon_holster_center no weapon_offset;
	// beretta esquerda = muzzle_flash2) + attachment do cano. Modelo sem o attachment: fica no manual
	// (place_gun). Usa so o slot: chamado na criacao e de novo quando o sinal do osso muda no canhoto.
	int skin_effects::bind_gun( slot& s, std::uintptr_t manager )
	{
		using namespace skin_fx_detail;
		using gun_t = skin_effect_gun_outlines::gun;

		s.gun_sign[ 0 ] = s.gun_sign[ 1 ] = 0.0f;
		auto bound_count{ 0 };
		for ( auto& g : s.gun )
		{
			g.bound = false;
			if ( g.handle == k_invalid || g.part >= s.gun_count ) continue;
			const gun_t* data = s.guns[ g.part ];
			if ( !data ) continue;
			const auto& carrier = data->carrier;
			if ( !has_attachment( s.target, carrier.name ) ) continue;

			// sinal da escala do osso da arma no bind (mesma regra das facas)
			bone b{};
			if ( !bone_at( s.target, data->body.bone, b ) && s.mirrored ) continue;
			const auto sign = b.scale < 0.0f ? -1.0f : 1.0f;
			s.gun_sign[ g.part ] = sign;

			if ( g.kind == gun_muzzle || g.kind == gun_muzzle_glow )
			{
				if ( !has_attachment( s.target, data->muzzle ) ) continue;
				constexpr float k_origin[ 3 ]{};
				// CP1 = o proprio attachment do cano (o callback canhoto nao mexe na posicao)
				matrix3x4 identity{};
				identity.m[ 0 ][ 0 ] = identity.m[ 1 ][ 1 ] = identity.m[ 2 ][ 2 ] = 1.0f;
				// CP0 = origem do osso; a ORIENTACAO dele e o frame do C_INIT_VelocityRandom (CP0 por
				// padrao) dos vpcf de cano (flames/sparks/smoke/embers/inferno/spikes/stars/frost/void
				// soltam com +Z = pra cima da arma). attachment_offset devolve a rotacao do osso (qb);
				// no canhoto com o osso ja espelhado (escala -1) a malha visivel e s*Rb, entao +Z de qb
				// aponta pra BAIXO da arma e +X pra tras (fogo saia pra baixo/dentro do cano). Frame
				// proprio que bate com a arma visivel = Rb * diag(-1,1,-1) (frente e cima iguais ao
				// visivel, lateral espelhada = o mesmo flip que o callback da no muzzle_flash): coluna 0
				// e 2 da rotacao do offset negadas. Translacao (posicao do CP0) inalterada.
				// Destro e canhoto com o osso ainda +1 (frames antes do espelho): identico ao de antes.
				auto cp0 = attachment_offset( carrier, k_origin, s.mirrored, sign );
				if ( s.mirrored && sign < 0.0f )
				{
					for ( auto i = 0; i < 3; ++i )
					{
						cp0.m[ i ][ 0 ] = -cp0.m[ i ][ 0 ];
						cp0.m[ i ][ 2 ] = -cp0.m[ i ][ 2 ];
					}
				}
				auto all = bind_attachment( manager, g.handle, 0, s.target, carrier.name, cp0 );
				all = bind_attachment( manager, g.handle, 1, s.target, data->muzzle, identity ) && all;
				g.bound = all;
			}
			else if ( g.kind == gun_contour_b )
			{
				// mesmos pontos com os conjuntos trocados: CP6..29 = meios, CP30..53 = contorno
				skin_effect_blades::blade swapped{ data->body };
				std::copy_n( &data->body.fill[ 0 ][ 0 ], k_blade_points * 3, &swapped.outline[ 0 ][ 0 ] );
				std::copy_n( &data->body.outline[ 0 ][ 0 ], k_blade_points * 3, &swapped.fill[ 0 ][ 0 ] );
				g.bound = bind_blade( manager, g.handle, s.target, swapped, carrier, s.mirrored, sign );
			}
			else
			{
				g.bound = bind_blade( manager, g.handle, s.target, data->body, carrier, s.mirrored, sign );
			}
			bound_count += g.bound ? 1 : 0;
		}
		return bound_count;
	}

	void skin_effects::update_gun( slot& s, const want& w, std::uintptr_t manager )
	{
		using namespace skin_fx_detail;

		// mao trocada: fonte da verdade = C_CSPlayerPawn::m_bLeftHanded (e o que liga o callback
		// canhoto do HUD weapon, sub_1808D9100); sem o campo cai na escala do osso
		bone part_bone{};
		const auto has_part_bone = w.gun_count && bone_at( w.target, w.guns[ 0 ]->body.bone, part_bone );
		const auto mirrored = w.left_handed_known ? w.left_handed : ( has_part_bone && part_bone.scale < 0.0f );

		const auto changed = !s.is_gun || w.target != s.target || w.source != s.source || w.def != s.def || w.style != s.style
			|| w.glow != s.glow || w.gun_area != s.gun_area || w.gun_silencer != s.gun_silencer || mirrored != s.mirrored
			|| w.guns[ 0 ] != s.guns[ 0 ] || w.guns[ 1 ] != s.guns[ 1 ];
		if ( changed )
		{
			const auto now = now_ms( );
			if ( s.target ) this->release( s, manager );
			if ( now < s.retry_ms ) return;

			// estilos de sprite que nascem SO no contorno (CP6..29): ganham o 2o efeito. glow ja usa
			// CP6..53; aura e os estilos novos (ropes/strips) ficam com um efeito so.
			const auto dense = w.style == 1 || w.style == 2 || w.style == 3 || w.style == 4 || w.style == 5 || w.style == 7;
			const auto want_contour = w.gun_area == 1 || w.gun_area == 2;
			const auto want_muzzle = w.gun_area == 0 || w.gun_area == 2;

			auto n{ 0 };
			auto ok{ true };
			auto add = [ & ]( int part, std::uint8_t kind, int style, int mode )
			{
				if ( n >= k_gun_effects ) return;
				auto& g = s.gun[ n++ ];
				g.part = static_cast< std::uint8_t >( part );
				g.kind = kind;
				g.bound = false;
				g.handle = this->create_effect( style, mode, w.target, manager );
				ok = ok && g.handle != k_invalid;
			};
			for ( auto p = 0; p < w.gun_count && p < 2; ++p )
			{
				if ( want_contour )
				{
					if ( w.style >= 0 ) add( p, gun_contour, w.style, blade );
					if ( w.style >= 0 && dense ) add( p, gun_contour_b, w.style, blade );
					if ( w.glow ) add( p, gun_contour_glow, k_glow_style, blade );
				}
				if ( want_muzzle )
				{
					if ( w.style >= 0 ) add( p, gun_muzzle, w.style, muzzle );
					if ( w.glow ) add( p, gun_muzzle_glow, k_glow_style, muzzle );
				}
			}

			if ( !ok || !n )
			{
				logging::console::print( xs( "[skin fx] gun def={} model={} style={} create FAILED effects={} (retry 1s)\n" ), w.def, w.model, w.style, n );
				this->release( s, manager );
				s.retry_ms = now + 1000;
				return;
			}

			s.target = w.target;
			s.source = w.source;
			s.def = w.def;
			s.style = w.style;
			s.glow = w.glow;
			s.mode = w.mode;
			s.is_weapon = true;
			s.is_gun = true;
			s.gun_area = w.gun_area;
			s.gun_silencer = w.gun_silencer;
			std::copy_n( w.guns, 2, s.guns );
			s.gun_count = w.gun_count;
			s.mirrored = mirrored;
			const auto bound_count = this->bind_gun( s, manager );

			const char* flip = !mirrored ? "none" : left_flip_is_muzzle( w.guns[ 0 ]->carrier.name ) ? "diag(-1,1,-1)" : "diag(1,-1,-1)";
			logging::console::print( xs( "[skin fx] gun def={} model={} style={} glow={} area={} silencer={} parts={} effects={} bound={}/{} carrier={} muzzle={} hand={} mirrored={} lefthanded_field={} bone_ok={} scale={:.2f} sign={:.0f}/{:.0f} flip={} muzzle_cp0={} ok={}\n" ),
				w.def, w.model, w.style, w.glow, w.gun_area, w.gun_silencer, w.gun_count, n, bound_count, n,
				w.guns[ 0 ]->carrier.name, w.guns[ 0 ]->muzzle, mirrored ? "L" : "R", mirrored, w.left_handed_known ? ( w.left_handed ? 1 : 0 ) : -1,
				has_part_bone, part_bone.scale, s.gun_sign[ 0 ], s.gun_sign[ 1 ], flip, muzzle_cp0_frame( s.mirrored, s.gun_sign[ 0 ], s.gun_area ), ok );
		}
		else if ( s.mirrored )
		{
			// canhoto: o osso da arma vira -1 alguns frames depois do m_bLeftHanded (log 08:30: AWP
			// mirrored=true scale=1.00 no bind) e a matriz depende desse sinal -> prende de novo
			for ( auto p = 0; p < s.gun_count && p < 2; ++p )
			{
				bone b{};
				if ( !s.guns[ p ] || !bone_at( s.target, s.guns[ p ]->body.bone, b ) ) continue;
				const auto sign = b.scale < 0.0f ? -1.0f : 1.0f;
				if ( sign == s.gun_sign[ p ] ) continue;
				const auto old = s.gun_sign[ p ];
				const auto bound_count = this->bind_gun( s, manager );
				logging::console::print( xs( "[skin fx] gun rebind def={} part={} hand=L sign {:.0f} -> {:.0f} bound={} muzzle_cp0={}\n" ), s.def, p, old, sign, bound_count, muzzle_cp0_frame( s.mirrored, s.gun_sign[ 0 ], s.gun_area ) );
				break;
			}
		}

		// cor/tamanho/densidade ao vivo (o editor mexe enquanto o efeito roda)
		const math::vector3 color{
			static_cast< float >( w.color & 0xff ),
			static_cast< float >( ( w.color >> 8 ) & 0xff ),
			static_cast< float >( ( w.color >> 16 ) & 0xff ) };
		const math::vector3 density{ std::clamp( w.density, 0.1f, 4.0f ), 0.0f, 0.0f };
		const math::vector3 size{ std::clamp( w.size, 0.25f, 3.0f ), 0.0f, 0.0f };
		for ( const auto& g : s.gun )
		{
			if ( g.handle == k_invalid ) continue;
			set_cp( manager, g.handle, 2, color );
			set_cp( manager, g.handle, 3, density );
			set_cp( manager, g.handle, 4, size );
		}

		this->place_gun( s, manager );
	}

	// Manual (atrasa 1 frame): so os efeitos de arma que NAO ficaram presos pelo motor (modelo sem o
	// attachment). Pontos no espaco do osso da arma (weapon_offset / weapon_r / weapon_l).
	void skin_effects::place_gun( const slot& s, std::uintptr_t manager )
	{
		using namespace skin_fx_detail;

		for ( const auto& g : s.gun )
		{
			if ( g.handle == k_invalid || g.bound || g.part >= s.gun_count ) continue;
			const auto* data = s.guns[ g.part ];
			bone b{};
			if ( !data || !bone_at( s.target, data->body.bone, b ) ) continue;

			if ( g.kind == gun_muzzle || g.kind == gun_muzzle_glow )
			{
				// canhoto (osso espelhado): frame da velocidade = qb * giro de 180 no Y (= Rb*diag(-1,1,-1),
				// mesma regra do bind_gun); q*(0,1,0,0) = (-z, w, x, -y)
				bone frame = b;
				if ( s.mirrored && b.scale < 0.0f )
				{
					frame.qx = -b.qz;
					frame.qy = b.qw;
					frame.qz = b.qx;
					frame.qw = -b.qy;
				}
				set_transform( manager, g.handle, 0, b.position, frame );
				set_transform( manager, g.handle, 1, local_to_world( b, data->muzzle_point ), frame );
				continue;
			}
			set_transform( manager, g.handle, 0, b.position, b );
			const auto& first = g.kind == gun_contour_b ? data->body.fill : data->body.outline;
			const auto& second = g.kind == gun_contour_b ? data->body.outline : data->body.fill;
			for ( auto i = 0; i < k_blade_points; ++i )
			{
				set_cp( manager, g.handle, k_blade_first_cp + i, local_to_world( b, first[ i ] ) );
				set_cp( manager, g.handle, k_blade_first_cp + k_blade_points + i, local_to_world( b, second[ i ] ) );
			}
		}
	}

	void skin_effects::on_render_stage( )
	{
		// de novo no inicio do render: o osso do viewmodel pode ter andado desde o
		// stage 7 (camera girando) — menos atraso entre faca e particula
		const auto manager = skin_fx_detail::particle_manager( );
		if ( manager && this->m_weapon.target ) this->place( this->m_weapon, manager );
	}

	void skin_effects::on_frame_stage_notify( )
	{
		using namespace skin_fx_detail;

		const auto local = systems::g_local.get( );
		const auto manager = particle_manager( );
		if ( !manager || !local.pawn || !local.is_alive )
		{
			if ( this->m_weapon.target ) this->release( this->m_weapon, manager );
			return;
		}

		auto& econ = g_econ_item_system;
		using category = econ_item_system::item_category;

		// so pro log de diagnostico
		math::vector3 eye{};
		if ( const auto node = memory::safe_read<std::uintptr_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 ) )
		{
			eye = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ).value_or( math::vector3{} );
			eye.z += memory::safe_read<math::vector3>( local.pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) ).value_or( math::vector3{} ).z;
		}

		auto make = [ & ]( std::uintptr_t target, std::uintptr_t source, std::int16_t def ) -> want
		{
			want w{};
			if ( !target || def <= 0 ) return w;
			const auto fx = settings::g_changer.skin_effects.get( local.team, def );
			const auto* item = econ.find_def( def );
			const auto knife = item && item->category == category::knife;
			const auto gun = item && item->category == category::gun;

			w.target = target;
			{
				const auto lh = SCHEMA( "C_CSPlayerPawn", "m_bLeftHanded"_hash );
				w.left_handed_known = lh > 0;
				w.left_handed = lh > 0 && memory::safe_read<bool>( local.pawn + lh ).value_or( false );
			}

			w.source = source;
			w.def = def;
			w.style = ( fx.style >= 0 && fx.style < k_style_count ) ? fx.style : -1;
			// glow como camada extra so faz sentido se o estilo principal nao for o proprio glow.
			// aura liga o glow sempre: linha forte na borda + lamina inteira acesa = o video.
			w.glow = ( fx.glow || w.style == k_aura_style || w.style == k_plasma_style ) && w.style != k_glow_style;
			w.is_weapon = knife || gun;
			w.eye = eye;
			w.color = fx.color;
			w.size = fx.size;
			w.density = fx.density;
			w.eye_angles = memory::safe_read<math::vector3>( local.pawn + SCHEMA( "C_CSPlayerPawn", "m_angEyeAngles"_hash ) ).value_or( math::vector3{} );
			// faca = contorno da lamina; arma = cano. Sem tabela (modelo custom/novo):
			// sem efeito (a malha inteira saia espalhada e foi removida a pedido).
			if ( knife )
			{
				std::copy_n( k_knife_root, 3, w.root_in_model );
				w.blade_count = skin_effect_blades::find( def, w.blades );
				if ( !w.blade_count ) return want{};
				w.mode = blade;

				// knife trail: linha central de cada lamina (mesma ordem/osso da tabela do contorno)
				if ( fx.trail >= 0 && fx.trail < k_trail_count )
				{
					const auto spines = skin_effect_blade_spines::find( def, w.spines );
					auto match = spines == w.blade_count;
					for ( auto i = 0; match && i < spines; ++i ) match = w.spines[ i ]->bone == w.blades[ i ]->bone;
					if ( match )
					{
						w.trail = fx.trail;
						w.trail_color = fx.trail_color;
						w.trail_width = fx.trail_width;
						w.trail_length = fx.trail_length;
					}
					else
					{
						w.spines[ 0 ] = w.spines[ 1 ] = nullptr;
					}
				}
			}
			else if ( gun )
			{
				// arma: area 0 = cano, 1 = contorno, 2 = os dois. Tabela por modelo do HUD
				// (skin_effects_gun_outlines.hpp); USP-S/M4A1-S tem uma entrada por estado do
				// silenciador (com silenciador o cano e a ponta dele = muzzle_flash2).
				w.model = model_key( target );
				w.is_gun = true;
				// persistido (skin_effect::area): 0 = cano, 2 = contorno, 3 = os dois. 1 NAO e contorno:
				// na v2-v7 (10-04) arma gravava 0 = "em volta" / 1 = "cano" e a config velha ainda tem
				// isso -> 1 continua cano. w.gun_area (interno) = 0 cano / 1 contorno / 2 os dois.
				w.gun_area = fx.area == 2 ? 1 : fx.area == 3 ? 2 : 0;
				if ( skin_effect_gun_outlines::has_silencer( w.model ) )
				{
					const auto field = SCHEMA( "C_CSWeaponBase", "m_bSilencerOn"_hash );
					// sem o campo: assume silenciador (estado padrao das duas)
					w.gun_silencer = field <= 0 || memory::safe_read<bool>( source + field ).value_or( true );
				}
				w.gun_count = skin_effect_gun_outlines::find( w.model, w.gun_silencer, w.guns );
				if ( !w.gun_count ) return want{};
				w.mode = muzzle;
			}
			else
			{
				return want{};
			}
			return w;
		};

		const auto arms = hud_arms( local.pawn );

		// arma/faca ativa
		{
			const auto weapon = active_weapon( local.pawn );
			const auto def = weapon ? weapon_def( weapon ) : std::int16_t{};
			const auto fx = def > 0 ? settings::g_changer.skin_effects.get( local.team, def ) : settings::changer::skin_effect{};
			// swap em andamento: o HUD da arma nova pode ainda nao existir -> target 0 solta
			const auto hud = ( arms && weapon && ( fx.active( ) || fx.trail_active( ) ) ) ? hud_for( arms, weapon ) : 0;
			this->update_slot( this->m_weapon, make( hud, weapon, def ), manager );
		}

	}

} // namespace features::changer
