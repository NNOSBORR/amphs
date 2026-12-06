#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>
#include "../../esp/primitive_buffer.hpp"

#include <core/features/changer/equipment.hpp>

#include <chrono>
#include <core/rendering/hud_fonts.hpp>

namespace features::misc {

	namespace chicken_detail {

		// Modelos que dividem o animgraph chicken.vnmgraph. Trocar entre eles e
		// seguro; o ovo (egg_pristine) usa outro graph e o assado nao tem graph —
		// SetModel pra eles no C_Chicken deixaria o controller do graph sem param.
		constexpr const char* k_breed_models[ ]{
			nullptr,
			"models/chicken/chicken.vmdl",
			"models/chicken/chicken_silkie.vmdl",
			"models/chicken/chicken_polish.vmdl",
			"models/chicken/chick.vmdl",
		};

		constexpr const char* k_effect_paths[ ]{
			"particles/pet_photo/feathers/photo_solo_feathers.vpcf",
			"particles/pet_photo/sparks/photo_solo_sparks.vpcf",
			"particles/pet_photo/confetti/photo_solo_confetti.vpcf",
			"particles/pet_photo/bubbles/photo_solo_bubbles.vpcf",
			"particles/pet_photo/fire/photo_solo_fire.vpcf",
			"particles/pet_photo/lightning/photo_solo_lightning.vpcf",
			"particles/pet_photo/lasers/photo_solo_lasers.vpcf",
			"particles/pet_photo/ufo/photo_solo_ufo.vpcf",
			"particles/pet_photo/explosion/photo_solo_explosion.vpcf",
		};

		static_assert( std::size( k_breed_models ) == std::size( chicken::k_breed_names ), "breed names/models out of sync" );
		static_assert( std::size( chicken::k_breed_colors ) == std::size( chicken::k_breed_names ), "breed names/colors out of sync" );
		static_assert( std::size( k_effect_paths ) == std::size( chicken::k_effect_names ), "effect names/paths out of sync" );

		constexpr std::uint32_t k_invalid_handle{ 0xffffffffu };

		[[nodiscard]] long long now_ms( )
		{
			return std::chrono::duration_cast< std::chrono::milliseconds >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
		}

		// CUtlStringToken: MurmurHash2 minusculo, seed 0x31415926 (mesmo do knives.cpp).
		[[nodiscard]] std::uint32_t string_token( std::string_view text )
		{
			constexpr std::uint32_t m{ 0x5bd1e995 };
			auto len = static_cast< std::uint32_t >( text.size( ) );
			auto h = 0x31415926u ^ len;
			const auto lower = [ & ]( std::size_t i ) -> std::uint32_t
				{
					const auto c = static_cast< unsigned char >( text[ i ] );
					return ( c >= 'A' && c <= 'Z' ) ? c + 32u : c;
				};

			std::size_t i{};
			while ( len >= 4 )
			{
				auto k = lower( i ) | ( lower( i + 1 ) << 8 ) | ( lower( i + 2 ) << 16 ) | ( lower( i + 3 ) << 24 );
				k *= m;
				k ^= k >> 24;
				k *= m;
				h *= m;
				h ^= k;
				i += 4;
				len -= 4;
			}

			switch ( len )
			{
			case 3: h ^= lower( i + 2 ) << 16; [[fallthrough]];
			case 2: h ^= lower( i + 1 ) << 8; [[fallthrough]];
			case 1: h ^= lower( i ); h *= m;
			}

			h ^= h >> 13;
			h *= m;
			h ^= h >> 15;
			return h;
		}

		[[nodiscard]] std::uint32_t entity_handle( std::uintptr_t entity )
		{
			const auto identity = memory::safe_read<std::uintptr_t>( entity + 0x10 ).value_or( 0 );
			if ( !identity )
			{
				return k_invalid_handle;
			}

			return memory::safe_read<std::uint32_t>( identity + 0x10 ).value_or( k_invalid_handle );
		}

		[[nodiscard]] std::uintptr_t scene_node( std::uintptr_t entity )
		{
			return memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
		}

		[[nodiscard]] std::string model_name( std::uintptr_t entity )
		{
			const auto node = scene_node( entity );
			if ( !node )
			{
				return {};
			}

			const auto name = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash )
				+ SCHEMA( "CModelState", "m_ModelName"_hash ) ).value_or( 0 );
			char buffer[ 256 ]{};
			return name && memory::safe_string( reinterpret_cast< const char* >( name ), buffer, sizeof( buffer ) ) ? std::string{ buffer } : std::string{};
		}

		[[nodiscard]] bool graph_compatible( std::string_view model )
		{
			return model == "models/chicken/chicken.vmdl" || model == "models/chicken/chicken_silkie.vmdl"
				|| model == "models/chicken/chicken_polish.vmdl" || model == "models/chicken/chick.vmdl";
		}

		[[nodiscard]] int breed_of( std::string_view model )
		{
			for ( auto i = 1; i < static_cast< int >( std::size( k_breed_models ) ); ++i )
			{
				if ( model == k_breed_models[ i ] )
				{
					return i;
				}
			}

			return 0;
		}

		[[nodiscard]] const char* life_stage( std::string_view model )
		{
			if ( model.find( "egg" ) != std::string_view::npos ) return "egg";
			if ( model.find( "chick.vmdl" ) != std::string_view::npos ) return "chick";
			if ( model.find( "roasted" ) != std::string_view::npos ) return "roasted";
			if ( model.find( "silkie" ) != std::string_view::npos ) return "hen (silkie)";
			if ( model.find( "polish" ) != std::string_view::npos ) return "hen (polish)";
			return "hen";
		}

		// Mesma receita do player_models/impacts: sem precache o SetModel acha so
		// o que ja esta no cache e o .vmdl vira o ERROR gigante.
		bool precache( const char* path, std::uint64_t kind )
		{
			const auto init_path_buffer = PATTERN( patterns::init_particle_path_buffer );
			const auto precache_resource = PATTERN( patterns::resource_system_precache );
			if ( !path || !init_path_buffer || !precache_resource || !addresses::globals::resource_system )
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
			buffer.m_unknown4 = kind;
			memory::call<void>( precache_resource, addresses::globals::resource_system, &buffer, "" );
			return true;
		}

		// Cache de precache por mapa (o resource morre com o mapa).
		std::unordered_map<std::string, bool> g_precached{};

		bool ensure_precached( const char* path, std::uint64_t kind )
		{
			if ( !path )
			{
				return false;
			}

			auto& done = g_precached[ path ];
			if ( !done )
			{
				done = precache( path, kind );
			}

			return done;
		}

		[[nodiscard]] std::uint32_t current_material_group( std::uintptr_t entity )
		{
			const auto node = scene_node( entity );
			return node ? memory::safe_read<std::uint32_t>( node + SCHEMA( "CSkeletonInstance", "m_materialGroup"_hash ) ).value_or( 0 ) : 0;
		}

		bool set_material_group( std::uintptr_t entity, std::uint32_t token )
		{
			const auto fn = PATTERN( patterns::set_material_group );
			const auto body = memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_CBodyComponent"_hash ) ).value_or( 0 );
			if ( !fn || !body )
			{
				return false;
			}

			memory::call<void>( fn, body, token );
			return true;
		}

		bool set_model( std::uintptr_t entity, const std::string& path )
		{
			const auto fn = PATTERN( patterns::set_player_model );
			if ( !fn || path.empty( ) || !ensure_precached( path.c_str( ), 'ldmv' ) )
			{
				return false;
			}

			memory::call<void>( fn, entity, path.c_str( ) );
			return true;
		}

		[[nodiscard]] std::string pet_name( std::uintptr_t entity )
		{
			const auto manager = SCHEMA( "C_Chicken", "m_AttributeManager"_hash );
			const auto item = SCHEMA( "C_AttributeContainer", "m_Item"_hash );
			const auto custom_name = SCHEMA( "C_EconItemView", "m_szCustomName"_hash );
			if ( !manager || !item || !custom_name )
			{
				return {};
			}

			const auto offset = manager + item + custom_name;

			char buffer[ 161 ]{};
			if ( !memory::safe_string( reinterpret_cast< const char* >( entity + offset ), buffer, sizeof( buffer ) ) )
			{
				return {};
			}

			return buffer;
		}

		[[nodiscard]] std::string controller_name( std::uintptr_t controller )
		{
			if ( !controller )
			{
				return {};
			}

			char buffer[ 128 ]{};
			if ( !memory::safe_string( reinterpret_cast< const char* >( controller + SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash ) ), buffer, sizeof( buffer ) ) )
			{
				return {};
			}

			return buffer;
		}

		// ── spawn de prop client-only (acessorios) ──────────────────────────────
		// Mesma receita do jogo: o proprio C_Chicken prende um prop_dynamic (a
		// tigela de racao) e o photobooth do pet prende os silly hats em
		// head_attach/eyewear_attach. Ver CEntitySpawner<C_BaseModelEntity>.

		constexpr auto& k_hat_models = accessory_models::hats;
		constexpr auto& k_eyewear_models = accessory_models::eyewear;

		static_assert( std::size( k_hat_models ) == std::size( chicken::k_hat_names ), "hat names/models out of sync" );
		static_assert( std::size( k_eyewear_models ) == std::size( chicken::k_eyewear_names ), "eyewear names/models out of sync" );

		struct entity_key
		{
			std::uint32_t hash{};
			std::uint32_t high{ 0xffffffffu };
			const char* name{};
		};

		[[nodiscard]] entity_key make_key( const char* name )
		{
			return { string_token( name ), 0xffffffffu, name };
		}

		struct alignas( 16 ) entity_spawner
		{
			std::uintptr_t vtable{};            // 0x00
			std::uint64_t reserved_08{};        // 0x08
			std::uintptr_t kv{};                // 0x10 CEntityKeyValues*
			std::uintptr_t kv_allocator{};      // 0x18 es + 0xD50
			std::uintptr_t factory{};           // 0x20
			char* alias{};                      // 0x28 CUtlString
			std::int32_t create_mode{};         // 0x30
			std::uint32_t spawn_group{};        // 0x34
			std::uint8_t reserved_38[ 8 ]{};    // 0x38
			float spawn_group_xform[ 12 ]{};    // 0x40 matrix3x4
			std::uint8_t tools_mode{};          // 0x70
			std::uint8_t kv_writing{};          // 0x71
			std::uint8_t reserved_72[ 6 ]{};    // 0x72
			std::uintptr_t callbacks{};         // 0x78
			std::uint8_t reserved_80[ 0x10 ]{}; // 0x80
			std::uintptr_t defer_queue{};       // 0x90 0 = cria na hora
			std::int32_t forced_index{ -1 };    // 0x98
			std::int32_t forced_serial{ -1 };   // 0x9C
			std::uint8_t reserved_a0{};         // 0xA0
		};

		static_assert( offsetof( entity_spawner, kv ) == 0x10 );
		static_assert( offsetof( entity_spawner, spawn_group ) == 0x34 );
		static_assert( offsetof( entity_spawner, spawn_group_xform ) == 0x40 );
		static_assert( offsetof( entity_spawner, tools_mode ) == 0x70 );
		static_assert( offsetof( entity_spawner, callbacks ) == 0x78 );
		static_assert( offsetof( entity_spawner, defer_queue ) == 0x90 );
		static_assert( offsetof( entity_spawner, forced_index ) == 0x98 );
		static_assert( sizeof( entity_spawner ) == 0xB0 );

		// CTransform do SetParent: pos + escala em .w, quaternion xyzw.
		struct alignas( 16 ) transform
		{
			float pos[ 3 ]{};
			float scale{ 1.0f };
			float quat[ 4 ]{ 0.0f, 0.0f, 0.0f, 1.0f };
		};

		// Handle "de verdade" (indice + serial), igual ao que o jogo grava em
		// parentname. identity+0x30 bit0 corrige o serial.
		[[nodiscard]] std::uint32_t full_handle( std::uintptr_t entity )
		{
			const auto identity = memory::safe_read<std::uintptr_t>( entity + 0x10 ).value_or( 0 );
			if ( !identity )
			{
				return k_invalid_handle;
			}

			const auto raw = memory::safe_read<std::uint32_t>( identity + 0x10 ).value_or( k_invalid_handle );
			const auto flags = memory::safe_read<std::uint32_t>( identity + 0x30 ).value_or( 0 );
			if ( raw == k_invalid_handle )
			{
				return k_invalid_handle;
			}

			return ( raw & 0x7fff ) | ( ( ( raw >> 15 ) - ( flags & 1 ) ) << 15 );
		}

		// lookup com checagem de serial: o slot de um prop que morreu pode ser
		// reusado por outra entidade e o ponteiro cru do slot mentiria.
		[[nodiscard]] std::uintptr_t resolve( std::uint32_t handle )
		{
			if ( handle == k_invalid_handle || handle == 0xfffffffeu || !addresses::globals::entity_list )
			{
				return 0;
			}

			const auto list = memory::safe_read<std::uintptr_t>( addresses::globals::entity_list ).value_or( 0 );
			if ( !list )
			{
				return 0;
			}

			const auto chunk = memory::safe_read<std::uintptr_t>( list + 0x10 + ( static_cast< std::uintptr_t >( ( handle & 0x7fff ) >> 9 ) * 8 ) ).value_or( 0 );
			if ( !chunk || chunk == ~0ull )
			{
				return 0;
			}

			const auto entry = chunk + static_cast< std::uintptr_t >( handle & 0x1ff ) * 112;
			if ( memory::safe_read<std::uint32_t>( entry + 0x10 ).value_or( k_invalid_handle ) != handle )
			{
				return 0;
			}

			const auto entity = memory::safe_read<std::uintptr_t>( entry ).value_or( 0 );
			return entity > 0x10000 ? entity : 0;
		}

		void release_kv( std::uintptr_t kv )
		{
			if ( !kv )
			{
				return;
			}

			const auto refs = memory::safe_read<std::int16_t>( kv + 0x20 ).value_or( 0 );
			(void) memory::safe_write<std::int16_t>( kv + 0x20, static_cast< std::int16_t >( refs - 1 ) );
			if ( refs - 1 > 0 )
			{
				return;
			}

			if ( const auto dtor = PATTERN( patterns::entity_kv_destroy ) )
			{
				memory::call<void>( dtor, kv );
				// operator delete do DLL ja e o g_pMemAlloc->Free do tier0 (overrides.cpp).
				::operator delete( reinterpret_cast< void* >( kv ) );
			}
		}

		// Cria uma entidade client-only `classname` no spawn group de
		// `group_source`. Com `attach`, vira filha de group_source naquele
		// attachment; com `model`, recebe o KV model. Devolve o handle.
		// SO NA THREAD DO JOGO (frame_stage_notify).
		[[nodiscard]] std::uint32_t spawn_client_entity( std::uintptr_t group_source, const char* classname, const char* model, const char* attach,
			std::initializer_list<std::pair<const char*, const char*>> extra_kv = {} )
		{
			const auto parent = group_source;
			const auto vtable = PATTERN( patterns::entity_spawner_vtable );
			const auto spawn = PATTERN( patterns::entity_spawner_spawn );
			const auto find_factory = PATTERN( patterns::entity_find_factory );
			const auto find_or_create = PATTERN( patterns::entity_kv_find_or_create );
			const auto set_string = PATTERN( patterns::entity_kv_set_string );
			const auto set_type = PATTERN( patterns::entity_kv3_set_type );
			if ( !vtable || !spawn || !find_factory || !find_or_create || !set_string || !set_type || !addresses::globals::game_entity_system )
			{
				logging::console::print( "[chicken] spawn {}: missing address vtable={} spawn={} factory={} kv={} str={} type={} es={}\n", classname,
					vtable != 0, spawn != 0, find_factory != 0, find_or_create != 0, set_string != 0, set_type != 0, addresses::globals::game_entity_system != 0 );
				return k_invalid_handle;
			}

			const auto es = memory::safe_read<std::uintptr_t>( addresses::globals::game_entity_system ).value_or( 0 );
			const auto identity = memory::safe_read<std::uintptr_t>( parent + 0x10 ).value_or( 0 );
			const auto parent_handle = full_handle( parent );
			if ( !es || !identity || parent_handle == k_invalid_handle )
			{
				logging::console::print( "[chicken] spawn {}: no entity system/identity (es={} identity={} handle={:x})\n", classname, es != 0, identity != 0, parent_handle );
				return k_invalid_handle;
			}

			// Mesmo spawn group do frango (como a tigela): o prop morre com o mapa.
			const auto spawn_group = memory::safe_read<std::uint32_t>( identity + 0x34 ).value_or( k_invalid_handle );
			if ( spawn_group == k_invalid_handle )
			{
				logging::console::print( "[chicken] spawn {}: parent has no spawn group\n", classname );
				return k_invalid_handle;
			}

			if ( model && !ensure_precached( model, 'ldmv' ) )
			{
				logging::console::print( "[chicken] spawn {}: precache failed for {}\n", classname, model );
				return k_invalid_handle;
			}

			entity_spawner spawner{};
			spawner.vtable = vtable;
			spawner.kv_allocator = es + 0xD50;
			spawner.spawn_group = spawn_group;
			spawner.spawn_group_xform[ 0 ] = spawner.spawn_group_xform[ 5 ] = spawner.spawn_group_xform[ 10 ] = 1.0f;

			const auto init = memory::safe_read<std::uintptr_t>( vtable ).value_or( 0 );
			if ( !init )
			{
				return k_invalid_handle;
			}

			memory::call<void>( init, &spawner );
			if ( !spawner.kv )
			{
				return k_invalid_handle;
			}

			spawner.factory = memory::call<std::uintptr_t>( find_factory, es, classname, &spawner.alias );
			if ( !spawner.factory )
			{
				logging::console::print( "[chicken] spawn {}: factory not found\n", classname );
				release_kv( spawner.kv );
				if ( spawner.alias )
				{
					::operator delete( spawner.alias );
				}

				return k_invalid_handle;
			}

			const auto member = [ & ]( const char* key )
				{
					const auto id = make_key( key );
					return memory::call<std::uintptr_t>( find_or_create, spawner.kv, &id );
				};

			spawner.kv_writing = 1;

			if ( const auto m = member( "classname" ) ) memory::call<void>( set_string, spawner.kv, m, classname );
			if ( model )
			{
				if ( const auto m = member( "model" ) ) memory::call<void>( set_string, spawner.kv, m, model );
			}

			if ( attach )
			{
				if ( const auto m = member( "parentAttachmentName" ) ) memory::call<void>( set_string, spawner.kv, m, attach );

				if ( const auto m = member( "parentname" ) )
				{
					memory::call<void>( set_type, m, 4, 38, 0, 0, 0, 0 );
					(void) memory::safe_write<std::uint64_t>( m + 8, parent_handle );
				}

				if ( const auto m = member( "useLocalOffset" ) )
				{
					memory::call<void>( set_type, m, 2, 13, 0, 0, 0, 0 );
					(void) memory::safe_write<std::uint8_t>( m + 8, 1 );
				}
			}

			// KVs extras como string (o spawn converte pro tipo do campo).
			for ( const auto& [ key, value ] : extra_kv )
			{
				if ( const auto m = member( key ) ) memory::call<void>( set_string, spawner.kv, m, value );
			}

			spawner.kv_writing = 0;

			auto handle{ k_invalid_handle };
			memory::call<void>( spawn, &spawner, &handle );
			logging::console::print( "[chicken] spawn {} model={} attach={} -> handle {:x} entity {:x}\n", classname,
				model ? model : "-", attach ? attach : "-", handle, resolve( handle ) );

			release_kv( spawner.kv );
			spawner.kv = 0;

			if ( spawner.alias )
			{
				::operator delete( spawner.alias );
				spawner.alias = nullptr;
			}

			return handle;
		}

		[[nodiscard]] std::uint32_t spawn_attached_prop( std::uintptr_t parent, const char* model, const char* attach )
		{
			return spawn_client_entity( parent, "prop_dynamic", model, attach );
		}

		void place_attached_prop( std::uintptr_t prop, std::uintptr_t parent, const char* attach, float scale, float height )
		{
			const auto set_parent = PATTERN( patterns::entity_set_parent );
			const auto set_local_scale = PATTERN( patterns::entity_set_local_scale );
			if ( !set_parent || !set_local_scale )
			{
				return;
			}

			transform xf{};
			xf.pos[ 2 ] = height;
			xf.scale = scale;
			const auto parented = memory::call<bool>( set_parent, prop, parent, string_token( attach ), &xf );
			memory::call<void>( set_local_scale, prop, scale );

			static long long s_last_log{};
			if ( const auto now = now_ms( ); now - s_last_log > 2000 )
			{
				s_last_log = now;
				logging::console::print( "[chicken] attach {} to {:x} ({}) scale={:.2f} height={:.1f} -> {}\n", prop, parent, attach, scale, height, parented );
			}
		}

		void remove_prop( std::uint32_t& handle )
		{
			if ( const auto prop = resolve( handle ) )
			{
				if ( const auto remove = PATTERN( patterns::entity_remove_hierarchy ) )
				{
					memory::call<void>( remove, prop );
				}
			}

			handle = k_invalid_handle;
		}

		[[nodiscard]] xdraw::color rainbow( float speed, float alpha )
		{
			const auto t = static_cast< float >( now_ms( ) % 100000 ) / 1000.0f * speed;
			const auto r = std::sinf( t ) * 0.5f + 0.5f;
			const auto g = std::sinf( t + 2.094f ) * 0.5f + 0.5f;
			const auto b = std::sinf( t + 4.188f ) * 0.5f + 0.5f;
			return { static_cast< std::uint8_t >( r * 255.0f ), static_cast< std::uint8_t >( g * 255.0f ), static_cast< std::uint8_t >( b * 255.0f ), static_cast< std::uint8_t >( alpha ) };
		}

		// ── pet seguidor / racao ────────────────────────────────────────────────

		constexpr float k_units_per_meter{ 52.49f };
		// Comedouro que o proprio C_Chicken usa (c_chicken.cpp: "feed"/"feed_anim").
		// Sequencias do .vmdl: full, empty, interact.
		constexpr const char* k_feed_model{ "models/chicken_feed/chicken_feed.vmdl" };

		// xorshift: sem <random> (statics com init dinamico geram guard, e o
		// build nao tem statics thread-safe).
		std::uint32_t g_rng{ 0x9e3779b9u };

		[[nodiscard]] float random01( )
		{
			g_rng ^= g_rng << 13;
			g_rng ^= g_rng >> 17;
			g_rng ^= g_rng << 5;
			return static_cast< float >( g_rng & 0xffffff ) / 16777216.0f;
		}

		[[nodiscard]] float dist2d( float ax, float ay, float bx, float by )
		{
			const auto dx = bx - ax;
			const auto dy = by - ay;
			return std::sqrtf( dx * dx + dy * dy );
		}

		[[nodiscard]] bool finite3( const math::vector3& v )
		{
			return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z );
		}

		// Filtro do frango que tambem ignora o dono: com o hull batendo no
		// jogador o frango "travava" encostado nele e o anti-preso teleportava.
		// trace_filter_init (IDA 10-08): skip[0] (+0x20) = handle com serial
		// corrigido (full_handle), skip[1] (+0x24) = -1, skip[2] = dono ou -1.
		// Poe o pawn no [1] no mesmo formato; o raw fica so de reserva.
		[[nodiscard]] systems::tracing::filter follower_filter( std::uintptr_t chicken_entity, std::uintptr_t pawn )
		{
			auto filter = systems::g_tracing.make_filter( chicken_entity, 0x1c3003, 4 );
			const auto own = static_cast< std::uint32_t >( filter.skip_handles[ 0 ] );
			auto pawn_id = k_invalid_handle;
			if ( own == full_handle( chicken_entity ) )
			{
				pawn_id = full_handle( pawn );
			}
			else if ( own == entity_handle( chicken_entity ) )
			{
				pawn_id = entity_handle( pawn );
			}

			if ( pawn_id != k_invalid_handle && filter.skip_handles[ 1 ] == -1 )
			{
				filter.skip_handles[ 1 ] = static_cast< int >( pawn_id );
			}

			return filter;
		}

		struct hull_shape
		{
			math::vector3 mins{};
			math::vector3 maxs{};
			float lift{}; // base do hull acima do pe: degrau/rampa ate aqui passa
		};

		[[nodiscard]] hull_shape follower_hull( float scale )
		{
			const auto half = std::clamp( 9.0f * scale, 3.0f, 12.0f );
			return { { -half, -half, 0.0f }, { half, half, std::max( 18.0f * scale, 6.0f ) }, 16.0f };
		}

		// Caminho livre de a ate b pro hull do frango (na altura do pe + lift).
		[[nodiscard]] bool hull_clear( const math::vector3& a, const math::vector3& b, const hull_shape& hull, const systems::tracing::filter& filter, std::uintptr_t pawn )
		{
			const math::vector3 start{ a.x, a.y, a.z + hull.lift };
			const math::vector3 end{ b.x, b.y, b.z + hull.lift };
			const auto trace = systems::g_tracing.trace_hull( start, end, hull.mins, hull.maxs, filter );
			if ( trace.hit_entity && trace.hit_entity == pawn )
			{
				return true;
			}

			return !trace.all_solid && trace.fraction >= 0.99f;
		}

		// Move o hull de `from` ate `to` no plano (z de from) e desliza o resto
		// ao longo da parede. blocked = encostou em algo.
		[[nodiscard]] math::vector3 sweep( const math::vector3& from, const math::vector3& to, const hull_shape& hull, const systems::tracing::filter& filter,
			std::uintptr_t pawn, bool& blocked )
		{
			blocked = false;
			const math::vector3 start{ from.x, from.y, from.z + hull.lift };
			const math::vector3 end{ to.x, to.y, from.z + hull.lift };
			const auto trace = systems::g_tracing.trace_hull( start, end, hull.mins, hull.maxs, filter );

			// all_solid = ja comecou dentro de algo (spawn/teleporte): deixa
			// andar pra sair, senao prende pra sempre. Dono = nao conta.
			if ( trace.all_solid || trace.fraction >= 1.0f || !finite3( trace.end_pos ) || ( trace.hit_entity && trace.hit_entity == pawn ) )
			{
				return { to.x, to.y, from.z };
			}

			blocked = true;
			auto hit = trace.end_pos;

			// So a parte horizontal da normal: o frango nao sobe parede.
			auto nx = trace.normal.x;
			auto ny = trace.normal.y;
			const auto nlen = std::sqrtf( nx * nx + ny * ny );
			if ( nlen > 0.001f )
			{
				nx /= nlen;
				ny /= nlen;
				auto rx = end.x - hit.x;
				auto ry = end.y - hit.y;
				const auto into = rx * nx + ry * ny;
				rx -= nx * into;
				ry -= ny * into;

				const math::vector3 slide_end{ hit.x + rx, hit.y + ry, hit.z };
				const auto slide = systems::g_tracing.trace_hull( hit, slide_end, hull.mins, hull.maxs, filter );
				if ( !slide.all_solid && finite3( slide.end_pos ) )
				{
					hit = slide.end_pos;
				}
			}

			return { hit.x, hit.y, from.z };
		}

		// Altura do chao embaixo de `at` (linha do pe + lift pra baixo).
		// 1 = achou (ground_z), 0 = sem chao ate 512u, -1 = trace invalido.
		[[nodiscard]] int find_ground( const math::vector3& at, float lift, const systems::tracing::filter& filter, float& ground_z )
		{
			const math::vector3 start{ at.x, at.y, at.z + lift };
			const math::vector3 end{ at.x, at.y, at.z - 512.0f };
			const auto trace = systems::g_tracing.trace( start, end, filter );
			if ( trace.all_solid || !std::isfinite( trace.end_pos.z ) )
			{
				return -1;
			}

			if ( trace.fraction >= 1.0f )
			{
				return 0;
			}

			if ( trace.fraction <= 0.0f )
			{
				return -1;
			}

			ground_z = trace.end_pos.z;
			return 1;
		}

		// Offset da atividade atual no C_Chicken, lido do proprio SetActivity
		// (`cmp dword [rcx+X], edx` = 39 91 X): anda com o layout a cada update
		// (0x1AE4 ate 1.41.9.6, 0x1B14 em 1.41.9.7). 0 = nao confere.
		[[nodiscard]] std::int32_t activity_offset( std::uintptr_t set_activity )
		{
			const auto head = memory::safe_read<std::array<std::uint8_t, 2>>( set_activity );
			if ( !head || ( *head )[ 0 ] != 0x39 || ( *head )[ 1 ] != 0x91 )
			{
				return 0;
			}
			const auto off = memory::safe_read<std::int32_t>( set_activity + 2 ).value_or( 0 );
			return off >= 0x1000 && off < 0x4000 ? off : 0;
		}

	} // namespace chicken_detail

	namespace client_props {
		std::uint32_t full_handle( std::uintptr_t entity ) { return chicken_detail::full_handle( entity ); }
		std::uintptr_t resolve( std::uint32_t handle ) { return chicken_detail::resolve( handle ); }
		std::string model_name( std::uintptr_t entity ) { return chicken_detail::model_name( entity ); }
		void remove( std::uint32_t& handle ) { chicken_detail::remove_prop( handle ); }
		std::uint32_t spawn_world( std::uintptr_t group_source, const char* model )
		{
			// Domo do sky chams: sem sombra (senao tapa o sol do mapa todo) e sem colisao.
			return chicken_detail::spawn_client_entity( group_source, "prop_dynamic", model, nullptr,
				{ { "disableshadows", "1" }, { "disablereceiveshadows", "1" }, { "solid", "0" } } );
		}
		std::uint32_t spawn_world( std::uintptr_t group_source, const char* model, bool shadows )
		{
			if ( !shadows ) return spawn_world( group_source, model );
			return chicken_detail::spawn_client_entity( group_source, "prop_dynamic", model, nullptr, { { "solid", "0" } } );
		}
		std::uint32_t spawn_world_anim( std::uintptr_t group_source, const char* model, bool shadows, const char* anim, bool loop )
		{
			const char* loop_value = loop ? "1" : "0";
			if ( shadows )
				return chicken_detail::spawn_client_entity( group_source, "prop_dynamic", model, nullptr,
					{ { "solid", "0" }, { "DefaultAnim", anim }, { "DefaultAnimLoop", loop_value } } );
			return chicken_detail::spawn_client_entity( group_source, "prop_dynamic", model, nullptr,
				{ { "disableshadows", "1" }, { "disablereceiveshadows", "1" }, { "solid", "0" },
				  { "DefaultAnim", anim }, { "DefaultAnimLoop", loop_value } } );
		}
		bool set_material_group( std::uintptr_t entity, const char* group )
		{
			return entity && group && chicken_detail::set_material_group( entity, chicken_detail::string_token( group ) );
		}
		std::uint32_t spawn( std::uintptr_t parent, const char* model, const char* attachment )
		{
			if ( !PATTERN( patterns::entity_set_parent ) || !PATTERN( patterns::entity_set_local_scale ) ) return invalid_handle;
			return chicken_detail::spawn_attached_prop( parent, model, attachment );
		}
		bool place( std::uintptr_t prop, std::uintptr_t parent, const char* attachment, const transform& xf )
		{
			const auto set_parent = PATTERN( patterns::entity_set_parent );
			const auto set_scale = PATTERN( patterns::entity_set_local_scale );
			if ( !prop || !parent || !set_parent || !set_scale ) return false;
			if ( !memory::call<bool>( set_parent, prop, parent, chicken_detail::string_token( attachment ), &xf ) ) return false;
			memory::call<void>( set_scale, prop, xf.scale );
			return true;
		}
	} // namespace client_props

	std::vector<std::uintptr_t> chicken::world_chickens( ) const
	{
		std::vector<std::uintptr_t> out{};
		for ( const auto& cached : systems::g_entities.get_by_type( systems::entities::type::chicken ) )
		{
			out.push_back( cached.ptr );
		}

		if ( const auto follower = chicken_detail::resolve( this->m_follower_published.load( std::memory_order_relaxed ) ) )
		{
			if ( std::find( out.begin( ), out.end( ), follower ) == out.end( ) )
			{
				out.push_back( follower );
			}
		}

		return out;
	}

	bool chicken::is_preview( std::uintptr_t entity )
	{
		const auto offset = SCHEMA( "C_Chicken", "m_bIsPreviewModel"_hash );
		return offset && memory::safe_read<bool>( entity + offset ).value_or( false );
	}

	chicken::group chicken::classify( std::uintptr_t entity ) const
	{
		// O pet seguidor nao tem m_owner (setar liga o label do HUD, que quer item).
		if ( const auto follower = this->m_follower_published.load( std::memory_order_relaxed );
			follower != chicken_detail::k_invalid_handle && chicken_detail::full_handle( entity ) == follower )
		{
			return group::my_pet;
		}

		// SCHEMA devolve 0 se o campo sumir num update: ler entity+0 daria lixo.
		const auto owner_offset = SCHEMA( "C_Chicken", "m_owner"_hash );
		if ( !owner_offset )
		{
			return group::map;
		}

		const auto owner_handle = memory::safe_read<std::uint32_t>( entity + owner_offset ).value_or( chicken_detail::k_invalid_handle );
		if ( owner_handle == chicken_detail::k_invalid_handle || owner_handle == 0 )
		{
			return group::map;
		}

		const auto owner = systems::g_entities.lookup( owner_handle );
		if ( !owner )
		{
			// Handle valido mas dono fora do cache (entrando/saindo): ainda e pet.
			return group::other_pet;
		}

		const auto local = systems::g_local.get( );
		return owner == local.controller ? group::my_pet : group::other_pet;
	}

	bool chicken::style_applies( group g ) const
	{
		const auto& cfg = settings::g_misc.m_chicken;
		switch ( cfg.style_target.value )
		{
		case 0: return g == group::my_pet;
		case 1: return g != group::map;
		default: return true;
		}
	}

	bool chicken::on_is_glowing( std::uintptr_t entity, std::uint32_t schema_hash ) const
	{
		if ( schema_hash != "C_Chicken"_hash || is_preview( entity ) )
		{
			return false;
		}

		const auto& cfg = settings::g_misc.m_chicken.m_groups[ static_cast< int >( this->classify( entity ) ) ];
		return cfg.glow.value && !cfg.hide.value;
	}

	bool chicken::on_get_glow_color( std::uintptr_t entity, std::uint32_t schema_hash, float* color ) const
	{
		if ( schema_hash != "C_Chicken"_hash || is_preview( entity ) )
		{
			return false;
		}

		const auto& cfg = settings::g_misc.m_chicken.m_groups[ static_cast< int >( this->classify( entity ) ) ];
		if ( !cfg.glow.value || cfg.hide.value )
		{
			return false;
		}

		color[ 0 ] = cfg.glow_color.value.r / 255.0f;
		color[ 1 ] = cfg.glow_color.value.g / 255.0f;
		color[ 2 ] = cfg.glow_color.value.b / 255.0f;
		color[ 3 ] = cfg.glow_color.value.a / 255.0f;
		return true;
	}

	bool chicken::on_generate_primitives( std::uintptr_t entity, std::uint32_t schema_hash, std::uintptr_t scene_object, std::uintptr_t primitive_buffer,
		void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_view ) const
	{
		if ( schema_hash != "C_Chicken"_hash || is_preview( entity ) )
		{
			return false;
		}

		const auto& cfg = settings::g_misc.m_chicken.m_groups[ static_cast< int >( this->classify( entity ) ) ];

		// Esconder = nao gerar primitiva nenhuma pro scene object do frango.
		if ( cfg.hide.value )
		{
			return true;
		}

		// Mesmo bit de prepass do chams de item: limpo enquanto ativo (per-pixel),
		// restaurado quando o grupo desliga.
		const auto set_prepass_bit = [ & ]( bool enable )
			{
				const auto flags = memory::safe_read<std::uint8_t>( scene_object + 0x78 );
				if ( !flags )
				{
					return;
				}

				const auto updated = enable
					? static_cast< std::uint8_t >( *flags | ( 1u << 3 ) )
					: static_cast< std::uint8_t >( *flags & ~( 1u << 3 ) );

				if ( updated != *flags )
				{
					(void) memory::safe_write<std::uint8_t>( scene_object + 0x78, updated );
				}
			};

		if ( !cfg.visible.enabled.value && !cfg.occluded.enabled.value )
		{
			set_prepass_bit( true );
			return false;
		}

		set_prepass_bit( false );

		const auto apply_layer = [ & ]( const xdraw::color& color, settings::esp::cham_ids material_id )
			{
				const auto before = features::esp::detail::read_primitive_buffer( primitive_buffer );
				const auto prev_count = before ? before->count( ) : -1;

				original_fn( a1, scene_object, scene_view, primitive_buffer );

				const auto after = features::esp::detail::read_primitive_buffer( primitive_buffer );
				const auto new_count = after ? after->count( ) : -1;
				if ( !after || prev_count < 0 || prev_count >= new_count )
				{
					return;
				}

				const auto material = systems::materials::find_colored(material_id, color, scene_object);
				if ( !material )
				{
					return;
				}

				for ( auto i = prev_count; i < new_count; ++i )
				{
					features::esp::detail::replace_primitive( after->at( i ), material, color );
				}
			};

		if ( cfg.occluded.enabled.value )
		{
			apply_layer( cfg.occluded.color.value, settings::esp::to_occluded_cham( cfg.occluded.material.value ) );
		}

		if ( cfg.visible.enabled.value )
		{
			apply_layer( cfg.visible.color.value, settings::esp::to_visible_cham( cfg.visible.material.value ) );
		}
		else
		{
			original_fn( a1, scene_object, scene_view, primitive_buffer );
		}

		return true;
	}

	void chicken::on_render( xdraw::draw_list& draw_list )
	{
		const auto& settings_cfg = settings::g_misc.m_chicken;
		const auto local = systems::g_local.get( );

		for ( const auto entity : this->world_chickens( ) )
		{
			if ( is_preview( entity ) )
			{
				continue;
			}

			const auto g = this->classify( entity );
			const auto& cfg = settings_cfg.m_groups[ static_cast< int >( g ) ];

			if ( cfg.hide.value || settings_cfg.hide_all.value )
			{
				continue;
			}

			if ( !cfg.name.value && !cfg.owner.value && !cfg.stage.value && !cfg.distance.value && !cfg.box.value && !cfg.owner_line.value )
			{
				continue;
			}

			const auto node = chicken_detail::scene_node( entity );
			const auto client_only = ( chicken_detail::full_handle( entity ) & 0x7fff ) >= 0x4000;
			if ( !node || ( !client_only && memory::safe_read<bool>( node + SCHEMA( "CGameSceneNode", "m_bDormant"_hash ) ).value_or( true ) ) )
			{
				continue;
			}

			const auto origin = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ).value_or( math::vector3{} );
			const auto distance = systems::g_view.origin( ).distance( origin ) * 0.01905f;
			if ( distance > cfg.max_distance.value )
			{
				continue;
			}

			const auto screen = systems::g_view.project( origin );
			if ( !systems::g_view.projection_valid( screen ) )
			{
				continue;
			}

			auto label_x = screen.x;
			auto y = screen.y + 2.0f;
			auto top_y = screen.y - 14.0f;

			if ( cfg.box.value )
			{
				const auto bounds = systems::g_bounds.get_oriented_item( entity );
				if ( bounds.valid )
				{
					const auto width = bounds.width( );
					const auto height = bounds.height( );
					draw_list.rect( bounds.min.x - 1.0f, bounds.min.y - 1.0f, width + 2.0f, height + 2.0f, { 0, 0, 0, 180 }, 2.0f );
					draw_list.rect( bounds.min.x, bounds.min.y, width, height, cfg.box_color.value, 1.0f );
					label_x = bounds.center( ).x;
					y = bounds.max.y + 2.0f;
					top_y = bounds.min.y - 13.0f;
				}
			}

			if ( cfg.owner_line.value && g != group::map )
			{
				const auto leader = systems::g_entities.lookup( memory::safe_read<std::uint32_t>( entity + SCHEMA( "C_Chicken", "m_leader"_hash ) ).value_or( chicken_detail::k_invalid_handle ) );
				const auto leader_node = leader ? chicken_detail::scene_node( leader ) : 0;
				if ( leader_node )
				{
					const auto leader_origin = memory::safe_read<math::vector3>( leader_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ).value_or( math::vector3{} );
					const auto leader_screen = systems::g_view.project( leader_origin );
					if ( systems::g_view.projection_valid( leader_screen ) )
					{
						draw_list.line( screen.x, screen.y, leader_screen.x, leader_screen.y, cfg.line_color.value, 1.0f );
					}
				}
			}

			const auto size = static_cast< rendering::fonts::size >( std::clamp( cfg.font_size.value, 0, 2 ) );
			const auto& family = cfg.font.value == 1 ? rendering::g_hud_fonts.bold
				: cfg.font.value == 2 ? rendering::g_fonts.smallest_pixel7
				: rendering::g_hud_fonts.medium;
			const auto style = static_cast< xdraw::text_style >( std::clamp( cfg.text_style.value, 0, 2 ) );

			xdraw::push_font( family[ size ] );

			const auto draw_centered = [ & ]( const std::string& text, float at_y, const xdraw::color& color )
				{
					const auto [w, h] = xdraw::measure_text( text );
					draw_list.text( std::floorf( label_x - w * 0.5f ), std::floorf( at_y ), text, color, style );
					return h;
				};

			if ( cfg.name.value )
			{
				std::string name{};
				if ( g == group::my_pet && settings_cfg.custom_name.value && !settings_cfg.name.value.empty( ) )
				{
					name = settings_cfg.name.value;
				}
				else
				{
					name = chicken_detail::pet_name( entity );
				}

				if ( name.empty( ) )
				{
					name = g == group::map ? "chicken" : "pet";
				}

				const auto [name_w, name_h] = xdraw::measure_text( name );
				(void) name_w;
				// top_y foi calculado pra fonte pixel (13px); sobe pela altura real.
				draw_centered( name, top_y + 13.0f - name_h - 1.0f, cfg.text_color.value );
			}

			if ( cfg.owner.value && g != group::map )
			{
				const auto owner = systems::g_entities.lookup( memory::safe_read<std::uint32_t>( entity + SCHEMA( "C_Chicken", "m_owner"_hash ) ).value_or( chicken_detail::k_invalid_handle ) );
				auto owner_name = owner == local.controller ? std::string{ "you" } : chicken_detail::controller_name( owner );
				if ( !owner_name.empty( ) )
				{
					y += draw_centered( owner_name, y, cfg.owner_color.value ) + 1.0f;
				}
			}

			if ( cfg.stage.value )
			{
				y += draw_centered( chicken_detail::life_stage( chicken_detail::model_name( entity ) ), y, cfg.stage_color.value ) + 1.0f;
			}

			if ( cfg.distance.value )
			{
				char buffer[ 32 ]{};
				std::snprintf( buffer, sizeof( buffer ), "%.0fm", distance );
				draw_centered( buffer, y, cfg.distance_color.value );
			}

			xdraw::pop_font( );
		}
	}

	void chicken::apply_style( std::uintptr_t entity, state& st, bool enabled )
	{
		const auto& cfg = settings::g_misc.m_chicken;
		const auto current_model = chicken_detail::model_name( entity );

		if ( !enabled )
		{
			this->restore( entity, st );
			return;
		}

		// Raca: so troca entre modelos do mesmo animgraph.
		const auto breed = std::clamp( cfg.breed.value, 0, static_cast< int >( std::size( chicken_detail::k_breed_models ) ) - 1 );
		if ( breed > 0 && chicken_detail::graph_compatible( current_model ) )
		{
			const std::string target = chicken_detail::k_breed_models[ breed ];
			if ( current_model != target )
			{
				if ( !st.model_overridden )
				{
					st.original_model = current_model;
					st.original_material_group = chicken_detail::current_material_group( entity );
				}

				if ( chicken_detail::set_model( entity, target ) )
				{
					st.model_overridden = true;
					st.applied_model = target;
					// SetModel recria o skeleton: a cor aplicada antes se perdeu.
					st.material_overridden = false;
				}
			}
		}
		else if ( breed == 0 && st.model_overridden )
		{
			if ( !st.original_model.empty( ) && current_model != st.original_model )
			{
				(void) chicken_detail::set_model( entity, st.original_model );
			}

			// SetModel recria o skeleton com o grupo default; o m_materialGroup do
			// servidor so re-networka quando muda, entao a cor do pet ficaria perdida.
			if ( st.original_material_group && chicken_detail::current_material_group( entity ) != st.original_material_group )
			{
				(void) chicken_detail::set_material_group( entity, st.original_material_group );
			}

			st.model_overridden = false;
			st.material_overridden = false;
			st.applied_model.clear( );
		}

		// Cor: material group "1".."N" da raca ATUAL (o modelo que esta no frango).
		const auto live_breed = chicken_detail::breed_of( chicken_detail::model_name( entity ) );
		const auto colors = color_count( live_breed );
		if ( colors > 0 && ( cfg.color.value > 0 || cfg.rainbow.value ) )
		{
			auto index = std::clamp( cfg.color.value, 1, colors );
			if ( cfg.rainbow.value )
			{
				const auto step_ms = static_cast< long long >( 1000.0f / std::max( cfg.rainbow_speed.value, 0.1f ) );
				index = 1 + static_cast< int >( ( chicken_detail::now_ms( ) / std::max( step_ms, 50ll ) ) % colors );
			}

			const auto token = chicken_detail::string_token( std::to_string( index ) );
			const auto current = chicken_detail::current_material_group( entity );
			if ( current != token )
			{
				if ( !st.material_overridden && !st.model_overridden )
				{
					st.original_material_group = current;
				}

				if ( chicken_detail::set_material_group( entity, token ) )
				{
					st.material_overridden = true;
				}
			}
		}
		else if ( st.material_overridden && !st.model_overridden )
		{
			if ( st.original_material_group && chicken_detail::current_material_group( entity ) != st.original_material_group )
			{
				(void) chicken_detail::set_material_group( entity, st.original_material_group );
			}

			st.material_overridden = false;
		}
	}

	void chicken::restore( std::uintptr_t entity, state& st )
	{
		if ( st.model_overridden && !st.original_model.empty( ) && chicken_detail::model_name( entity ) != st.original_model )
		{
			(void) chicken_detail::set_model( entity, st.original_model );
		}

		if ( ( st.model_overridden || st.material_overridden ) && st.original_material_group
			&& chicken_detail::current_material_group( entity ) != st.original_material_group )
		{
			(void) chicken_detail::set_material_group( entity, st.original_material_group );
		}

		st.model_overridden = false;
		st.material_overridden = false;
		st.applied_model.clear( );
	}

	void chicken::update_effect( std::uintptr_t entity, state& st, bool enabled )
	{
		const auto& cfg = settings::g_misc.m_chicken;
		const auto particle_manager = addresses::globals::particle_manager ? memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 ) : 0;
		if ( !particle_manager )
		{
			return;
		}

		const auto destroy = [ & ]( )
			{
				if ( st.effect_index != chicken_detail::k_invalid_handle )
				{
					memory::call<void>( PATTERN( patterns::particle_destroy_effect ), particle_manager, st.effect_index, true, true );
					st.effect_index = chicken_detail::k_invalid_handle;
				}
			};

		if ( !enabled )
		{
			destroy( );
			return;
		}

		const auto now = chicken_detail::now_ms( );
		const auto interval = static_cast< long long >( std::clamp( cfg.effect_interval.value, 0.25f, 30.0f ) * 1000.0f );
		if ( st.effect_index != chicken_detail::k_invalid_handle && now - st.effect_spawned_ms < interval )
		{
			return;
		}

		destroy( );

		const auto type = std::clamp( cfg.effect_type.value, 0, static_cast< int >( std::size( chicken_detail::k_effect_paths ) ) - 1 );
		const auto path = chicken_detail::k_effect_paths[ type ];
		if ( !chicken_detail::ensure_precached( path, 'fcpv' ) )
		{
			return;
		}

		auto effect_index{ chicken_detail::k_invalid_handle };
		memory::call<int*>( PATTERN( patterns::particle_create_effect ), particle_manager, &effect_index, path, 8, 0ll, 0ll, 0ll, 0 );
		if ( effect_index == chicken_detail::k_invalid_handle )
		{
			return;
		}

		struct
		{
			std::intptr_t xy{ 0x7f7fffff7f7fffffll };
			int z{ 0x7f7fffff };
		} default_pos;

		memory::call<bool>( PATTERN( patterns::particle_set_entity_binding ), particle_manager, effect_index, 0, entity, 1, nullptr, &default_pos, 1, 0ll );
		st.effect_index = effect_index;
		st.effect_spawned_ms = now;
	}

	void chicken::release( state& st, bool remove_props )
	{
		// Frango sumiu do cache: o prop (filho, handle com serial) ainda pode
		// estar vivo e solto no mundo — remove se ainda resolver. No level
		// shutdown o spawn group do mapa leva tudo junto: so esquecer os handles.
		if ( remove_props )
		{
			chicken_detail::remove_prop( st.hat_handle );
			chicken_detail::remove_prop( st.eyewear_handle );
		}

		st.hat_handle = chicken_detail::k_invalid_handle;
		st.eyewear_handle = chicken_detail::k_invalid_handle;

		const auto particle_manager = addresses::globals::particle_manager ? memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 ) : 0;
		if ( particle_manager && st.effect_index != chicken_detail::k_invalid_handle )
		{
			memory::call<void>( PATTERN( patterns::particle_destroy_effect ), particle_manager, st.effect_index, true, true );
		}

		st.effect_index = chicken_detail::k_invalid_handle;
	}

	void chicken::update_animation( std::uintptr_t entity, state& st, bool enabled )
	{
		static_assert( std::size( k_anim_names ) == std::size( k_anim_activity ), "anim names/activities out of sync" );

		const auto set_activity = PATTERN( patterns::chicken_set_activity );
		if ( !set_activity )
		{
			return;
		}

		// Sem controller de graph (dormente/sem modelo) nao ha pra onde empurrar.
		if ( !memory::safe_read<std::uintptr_t>( entity + 0x1130 ).value_or( 0 ) )
		{
			return;
		}

		if ( enabled )
		{
			const auto index = std::clamp( settings::g_misc.m_chicken.anim.value, 0, static_cast< int >( std::size( k_anim_activity ) ) - 1 );
			// SetActivity compara antes de empurrar: chamar todo frame e barato e
			// reaplica quando o sorteio de idle do jogo (vfunc 146) troca a acao.
			memory::call<void>( set_activity, entity, k_anim_activity[ index ], -1 );
			st.anim_forced = true;
		}
		else if ( st.anim_forced )
		{
			memory::call<void>( set_activity, entity, 0, -1 );
			st.anim_forced = false;
		}
	}

	void chicken::update_accessories( std::uintptr_t entity, state& st, bool enabled )
	{
		const auto& cfg = settings::g_misc.m_chicken;
		const auto hat = enabled ? std::clamp( cfg.hat.value, 0, static_cast< int >( std::size( k_hat_names ) ) - 1 ) : 0;
		const auto eyewear = enabled ? std::clamp( cfg.eyewear.value, 0, static_cast< int >( std::size( k_eyewear_names ) ) - 1 ) : 0;

		// Escala do photobooth por fase: pintinho 1.0, adulto 0.55.
		const auto model = chicken_detail::model_name( entity );
		const auto base_scale = model.find( "chick.vmdl" ) != std::string::npos ? 1.0f : 0.55f;
		const auto scale = base_scale * std::clamp( cfg.hat_scale.value, 0.1f, 5.0f );
		const auto height = cfg.hat_height.value;

		// Frango dormente (fora do PVS) nao atualiza: o chapeu ficaria parado no ar.
		const auto node = chicken_detail::scene_node( entity );
		// Entidade client-only (indice >= 0x4000, ex.: o pet seguidor) nao tem
		// dormencia de rede — o m_bDormant dela nao significa "fora do PVS".
		// O pet do painel do menu tambem nao vive no PVS.
		const auto client_only = ( chicken_detail::full_handle( entity ) & 0x7fff ) >= 0x4000 || is_preview( entity );
		const auto dormant = !node || ( !client_only && memory::safe_read<bool>( node + SCHEMA( "CGameSceneNode", "m_bDormant"_hash ) ).value_or( true ) );

		const auto sync = [ & ]( std::uint32_t& handle, int& applied, long long& retry_ms, int wanted, const char* const* models, const char* attach )
			{
				auto prop = chicken_detail::resolve( handle );
				if ( !prop )
				{
					handle = chicken_detail::k_invalid_handle;
					applied = 0;
				}

				if ( prop && ( applied != wanted || dormant || wanted == 0 ) )
				{
					chicken_detail::remove_prop( handle );
					prop = 0;
					applied = 0;
				}

				if ( wanted == 0 || dormant )
				{
					return;
				}

				if ( !prop )
				{
					// Falha (modelo carregando, attachment sem skeleton): tenta de novo em 1s.
					const auto now = chicken_detail::now_ms( );
					if ( now < retry_ms )
					{
						return;
					}

					handle = chicken_detail::spawn_attached_prop( entity, models[ wanted ], attach );
					prop = chicken_detail::resolve( handle );
					if ( !prop )
					{
						handle = chicken_detail::k_invalid_handle;
						retry_ms = now + 1000;
						return;
					}

					applied = wanted;
					chicken_detail::place_attached_prop( prop, entity, attach, scale, height );
					return;
				}

				if ( st.accessory_scale != scale || st.accessory_height != height )
				{
					chicken_detail::place_attached_prop( prop, entity, attach, scale, height );
				}
			};

		sync( st.hat_handle, st.hat_index, st.hat_retry_ms, hat, chicken_detail::k_hat_models, "head_attach" );
		sync( st.eyewear_handle, st.eyewear_index, st.eyewear_retry_ms, eyewear, chicken_detail::k_eyewear_models, "eyewear_attach" );

		st.accessory_scale = scale;
		st.accessory_height = height;
	}

	void chicken::update_look_at( std::uintptr_t entity, state& st, bool enabled )
	{
		const auto look_at = PATTERN( patterns::chicken_look_at );
		// 0x1130 = controller do animgraph (CCS2ChickenGraphController*), membro
		// do C_BaseAnimGraph fora do schema — cravado, anda com o layout.
		const auto ctrl = memory::safe_read<std::uintptr_t>( entity + 0x1130 ).value_or( 0 );
		if ( !look_at || !ctrl )
		{
			return;
		}

		if ( enabled )
		{
			// Alvo = camera (primeira ou terceira pessoa). O wrapper do jogo
			// converte pro vetor local da cabeca que o graph espera.
			const auto target = systems::g_view.origin( );
			memory::call<void>( look_at, entity, &target );
			st.look_forced = true;
			return;
		}

		if ( !st.look_forced )
		{
			return;
		}

		// Nao existe "clear" no jogo: zera m_bHasLookatTarget na mao.
		// param = (*(void***)(*(ctrl+0x190) + 0x10))[*(int16*)(ctrl+0x198)], valor em +0x18.
		const auto record = memory::safe_read<std::uintptr_t>( ctrl + 0x190 ).value_or( 0 );
		const auto index = memory::safe_read<std::int16_t>( ctrl + 0x198 ).value_or( -1 );
		if ( record && index >= 0 )
		{
			const auto params = memory::safe_read<std::uintptr_t>( record + 0x10 ).value_or( 0 );
			const auto param = params ? memory::safe_read<std::uintptr_t>( params + static_cast< std::uintptr_t >( index ) * 8 ).value_or( 0 ) : 0;
			if ( param )
			{
				(void) memory::safe_write<bool>( param + 0x18, false );
			}
		}

		st.look_forced = false;
	}

	void chicken::update_scale( std::uintptr_t entity, state& st, bool enabled )
	{
		const auto set_local_scale = PATTERN( patterns::entity_set_local_scale );
		const auto node = chicken_detail::scene_node( entity );
		const auto scale_offset = SCHEMA( "CGameSceneNode", "m_flScale"_hash );
		if ( !set_local_scale || !node || !scale_offset )
		{
			return;
		}

		const auto current = memory::safe_read<float>( node + scale_offset ).value_or( 1.0f );
		const auto wanted = std::clamp( settings::g_misc.m_chicken.scale.value, 0.1f, 10.0f );

		if ( enabled && std::fabsf( wanted - 1.0f ) > 0.001f )
		{
			if ( !st.scale_overridden )
			{
				st.original_scale = current;
			}

			// A escala da fase de vida vem do servidor; reaplica se um network
			// update sobrescrever.
			const auto target = st.original_scale * wanted;
			if ( std::fabsf( current - target ) > 0.001f )
			{
				memory::call<void>( set_local_scale, entity, target );
			}

			st.scale_overridden = true;
		}
		else if ( st.scale_overridden )
		{
			if ( std::fabsf( current - st.original_scale ) > 0.001f )
			{
				memory::call<void>( set_local_scale, entity, st.original_scale );
			}

			st.scale_overridden = false;
		}
	}

	void chicken::on_frame_stage_notify( )
	{
		const auto& cfg = settings::g_misc.m_chicken;

		// hide all = convar nativo r_drawchickens (o jogo pula o render inteiro).
		// Compara com o valor REAL: e convar de cheat e o engine pode reseta-lo no
		// connect/troca de mapa. So escreve enquanto a opcao estiver ligada, ou uma
		// vez ao desligar (pra devolver o default).
		if ( addresses::globals::cvar && ( cfg.hide_all.value || this->m_hide_applied ) )
		{
			const auto convar = CONVAR( "r_drawchickens" );
			const auto address = convar ? reinterpret_cast< std::uintptr_t >( convar ) + offsetof( c_convar, m_value ) : 0;
			const auto current = address ? memory::safe_read<bool>( address ) : std::nullopt;
			if ( current && *current != !cfg.hide_all.value )
			{
				(void) memory::safe_write<bool>( address, !cfg.hide_all.value );
			}

			this->m_hide_applied = cfg.hide_all.value;
		}

		// mute = GameInterfaceAPI.SetChickenAudioSuppressed(id, bool), o mesmo que
		// o photobooth do pet usa ('pet_photobooth'). O suppress e guardado por id,
		// entao o nosso ('amphs') nao e desfeito quando o photobooth fecha.
		// Reenvio a cada 5s so cobre o painel ainda nao ter subido na troca de mapa.
		{
			const auto now = chicken_detail::now_ms( );
			const auto changed = cfg.mute.value != this->m_mute_applied;
			if ( changed || ( cfg.mute.value && now - this->m_mute_sent_ms > 5000 ) )
			{
				const auto script = cfg.mute.value
					? "if(typeof GameInterfaceAPI!=='undefined'&&GameInterfaceAPI.SetChickenAudioSuppressed)GameInterfaceAPI.SetChickenAudioSuppressed('amphs',true);"
					: "if(typeof GameInterfaceAPI!=='undefined'&&GameInterfaceAPI.SetChickenAudioSuppressed)GameInterfaceAPI.SetChickenAudioSuppressed('amphs',false);";

				if ( features::preview::run_panorama_script( script ) )
				{
					this->m_mute_applied = cfg.mute.value;
				}

				this->m_mute_sent_ms = now;
			}
		}

		this->update_follower( );

		std::unordered_map<std::uint32_t, bool> seen{};

		for ( const auto entity : this->world_chickens( ) )
		{
			const auto handle = chicken_detail::entity_handle( entity );
			if ( handle == chicken_detail::k_invalid_handle )
			{
				continue;
			}

			// Preview do menu/photobooth (C_Chicken com m_bIsPreviewModel) nao e nosso.
			if ( is_preview( entity ) )
			{
				continue;
			}

			const auto g = this->classify( entity );
			const auto applies = this->style_applies( g );

			auto& st = this->m_states[ handle ];
			if ( st.entity != entity )
			{
				this->release( st, true );
				st = state{};
				st.entity = entity;
			}

			seen[ handle ] = true;

			this->apply_style( entity, st, cfg.style.value && applies );
			const auto hidden = cfg.hide_all.value || cfg.m_groups[ static_cast< int >( g ) ].hide.value;
			// O chapeu e um prop_dynamic separado: nem o hide do chams nem o
			// r_drawchickens o escondem.
			this->update_accessories( entity, st, cfg.accessories.value && applies && !hidden );

			// Seguidor andando/comendo: a atividade e dele (walk/run/feed);
			// forcar "dance" por cima fazia o frango deslizar parado no clipe.
			const auto is_follower = this->m_follower_handle != chicken_detail::k_invalid_handle
				&& chicken_detail::full_handle( entity ) == this->m_follower_handle;
			const auto follower_busy = is_follower && this->m_follower_busy;

			// Frango de mapa/de outro jogador perto da racao cheia: bica (so visual).
			if ( !is_follower )
			{
				auto near_food = false;
				if ( this->m_food_full && !this->m_food_in_menu && chicken_detail::resolve( this->m_food_handle ) )
				{
					if ( const auto node = chicken_detail::scene_node( entity ) )
					{
						const auto at = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ).value_or( math::vector3{} );
						near_food = chicken_detail::dist2d( at.x, at.y, this->m_food_pos.x, this->m_food_pos.y ) < 48.0f
							&& std::fabsf( at.z - this->m_food_pos.z ) < 24.0f;
					}
				}

				const auto set_activity = PATTERN( patterns::chicken_set_activity );
				if ( set_activity && memory::safe_read<std::uintptr_t>( entity + 0x1130 ).value_or( 0 ) && !( cfg.animation.value && applies ) )
				{
					if ( near_food )
					{
						memory::call<void>( set_activity, entity, 9, -1 );
						st.food_forced = true;
					}
					else if ( st.food_forced )
					{
						memory::call<void>( set_activity, entity, 0, -1 );
						st.food_forced = false;
					}
				}
			}

			this->update_animation( entity, st, cfg.animation.value && applies && !follower_busy );
			this->update_look_at( entity, st, cfg.look_at_me.value && applies );
			this->update_scale( entity, st, cfg.style.value && applies );
			this->update_effect( entity, st, cfg.effect.value && applies && !cfg.hide_all.value && !cfg.m_groups[ static_cast< int >( g ) ].hide.value );
		}

		for ( auto it = this->m_states.begin( ); it != this->m_states.end( ); )
		{
			if ( !seen.contains( it->first ) )
			{
				this->release( it->second, true );
				it = this->m_states.erase( it );
			}
			else
			{
				++it;
			}
		}
	}

	void chicken::remove_follower( )
	{
		chicken_detail::remove_prop( this->m_follower_handle );
		this->m_follower_published.store( chicken_detail::k_invalid_handle );
		this->m_follower_model.clear( );
		this->m_follower_stage = -1;
		this->m_follower_scale = -1.0f;
		this->m_follower_has_last = false;
		this->m_follower_busy = false;
		this->m_follower_moving = false;
		this->m_follower_wandering = false;
		this->m_follower_progress_ms = 0;
		this->m_follower_air_ms = 0;
		this->m_follower_vz = 0.0f;
		this->m_food_eat_until_ms = 0;
		this->m_trail.clear( );
		this->m_trail_has_player = false;
	}

	// O pet seguidor anda com movimento NOSSO: a posicao fica guardada aqui e e
	// reescrita todo frame (a root motion da animacao e descartada). Antes a root
	// motion empurrava o frango pra onde ele olhava, o ponto de seguir girava
	// junto com a camera (virar = o frango dar a volta em voce), o hull batia no
	// proprio jogador e o anti-preso teleportava.
	//
	// Agora ele segue o RASTRO do jogador (pontos no chao por onde voce passou),
	// entao nao corta caminho atraves de parede; com visada livre ate voce vai
	// reto. Para a `follow distance` de voce e, parado, passeia em volta.
	void chicken::update_follower( )
	{
		using chicken_detail::dist2d;

		const auto& cfg = settings::g_misc.m_chicken;
		const auto local = systems::g_local.get( );
		const auto pawn = local.is_alive ? local.pawn : 0;

		if ( !cfg.follower.value || !pawn )
		{
			if ( this->m_follower_handle != chicken_detail::k_invalid_handle )
			{
				this->remove_follower( );
			}

			this->m_trail.clear( );
			this->m_trail_has_player = false;
			this->m_follower_busy = false;
			return;
		}

		const auto set_origin = PATTERN( patterns::entity_set_abs_origin );
		const auto set_angles = PATTERN( patterns::entity_set_abs_angles );
		const auto set_scale = PATTERN( patterns::entity_set_abs_scale );
		const auto set_activity = PATTERN( patterns::chicken_set_activity );
		const auto set_life_stage = PATTERN( patterns::chicken_set_life_stage );
		if ( !set_origin || !set_angles || !set_scale || !set_activity )
		{
			return;
		}

		// Ovo usa outro animgraph: o seguidor comeca no pintinho.
		const auto stage = std::clamp( cfg.fake_stage.value, 1, 3 );
		const auto breed = fake_breed_index( cfg.breed.value );
		const std::string model = stage == 1 ? chicken_detail::k_breed_models[ 4 ] : chicken_detail::k_breed_models[ 1 + breed ];
		// Escala da fase (ApplyPetVisuals do jogo). O "scale" do style changer
		// entra por cima pelo update_scale, porque o seguidor conta como meu pet.
		const auto scale = stage == 1 ? 0.25f : stage == 2 ? 0.6f : 1.0f;

		const auto pawn_node = chicken_detail::scene_node( pawn );
		if ( !pawn_node )
		{
			return;
		}

		const auto now = chicken_detail::now_ms( );
		const auto player = memory::safe_read<math::vector3>( pawn_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ).value_or( math::vector3{} );
		if ( !chicken_detail::finite3( player ) )
		{
			return;
		}

		const auto flags = memory::safe_read<std::uint32_t>( pawn + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) ).value_or( 0 );
		const auto on_ground = ( flags & cstypes::entity_flags::on_ground ) != 0;
		const auto follow_units = std::clamp( cfg.follow_distance.value, 1.0f, 10.0f ) * chicken_detail::k_units_per_meter;

		// ── rastro ──────────────────────────────────────────────────────────
		// Pulo grande de uma vez = respawn/teleporte do jogador: o rastro velho
		// nao serve mais e o frango reaparece atras de voce.
		auto player_jumped = false;
		if ( this->m_trail_has_player )
		{
			const auto jx = player.x - this->m_trail_player.x;
			const auto jy = player.y - this->m_trail_player.y;
			const auto jz = player.z - this->m_trail_player.z;
			player_jumped = jx * jx + jy * jy + jz * jz > 320.0f * 320.0f;
		}

		if ( player_jumped )
		{
			this->m_trail.clear( );
		}

		this->m_trail_player = { player.x, player.y, player.z };
		this->m_trail_has_player = true;

		if ( on_ground && ( this->m_trail.empty( ) || dist2d( this->m_trail.back( ).x, this->m_trail.back( ).y, player.x, player.y ) > 24.0f
			|| std::fabsf( this->m_trail.back( ).z - player.z ) > 12.0f ) )
		{
			this->m_trail.push_back( { player.x, player.y, player.z } );
			while ( this->m_trail.size( ) > 512 )
			{
				this->m_trail.pop_front( );
			}
		}

		const auto hull = chicken_detail::follower_hull( scale );

		// Ponto seguro pra (re)aparecer: no rastro, `follow distance` atras de
		// voce. Sem rastro, atras da camera, clipado contra parede.
		const auto safe_point = [ & ]( ) -> math::vector3
			{
				if ( this->m_trail.size( ) >= 2 )
				{
					auto acc = dist2d( this->m_trail.back( ).x, this->m_trail.back( ).y, player.x, player.y );
					for ( auto i = static_cast< int >( this->m_trail.size( ) ) - 1; i > 0; --i )
					{
						if ( acc >= follow_units * 0.8f )
						{
							return { this->m_trail[ i ].x, this->m_trail[ i ].y, this->m_trail[ i ].z };
						}

						acc += dist2d( this->m_trail[ i ].x, this->m_trail[ i ].y, this->m_trail[ i - 1 ].x, this->m_trail[ i - 1 ].y );
					}

					return { this->m_trail.front( ).x, this->m_trail.front( ).y, this->m_trail.front( ).z };
				}

				const auto yaw = systems::g_view.angles( ).y * 0.0174532925f;
				const auto back = std::min( follow_units, 96.0f );
				math::vector3 behind{ player.x - std::cosf( yaw ) * back, player.y - std::sinf( yaw ) * back, player.z };

				const math::vector3 start{ player.x, player.y, player.z + hull.lift };
				const math::vector3 end{ behind.x, behind.y, player.z + hull.lift };
				const auto trace = systems::g_tracing.trace_hull( start, end, hull.mins, hull.maxs, pawn );
				if ( !trace.all_solid && trace.fraction < 1.0f && chicken_detail::finite3( trace.end_pos ) )
				{
					behind.x = trace.end_pos.x;
					behind.y = trace.end_pos.y;
				}

				return behind;
			};

		// ── spawn ───────────────────────────────────────────────────────────
		auto chicken_entity = chicken_detail::resolve( this->m_follower_handle );
		if ( chicken_entity && this->m_follower_model != model )
		{
			this->remove_follower( );
			chicken_entity = 0;
		}

		if ( !chicken_entity )
		{
			if ( now < this->m_follower_retry_ms )
			{
				return;
			}

			this->m_follower_retry_ms = now + 1000;
			this->m_follower_handle = chicken_detail::spawn_client_entity( pawn, "chicken", nullptr, nullptr );
			chicken_entity = chicken_detail::resolve( this->m_follower_handle );
			if ( !chicken_entity || !chicken_detail::set_model( chicken_entity, model ) )
			{
				this->remove_follower( );
				return;
			}

			// Mesma sequencia do preview do time: OnDataChanged(2) + refresh de render.
			memory::call_vfunc<void>( chicken_entity, 113, 2 );
			memory::call_vfunc<void>( chicken_entity, 109 );

			const auto spot = safe_point( );
			const math::vector3 angles{ 0.0f, systems::g_view.angles( ).y, 0.0f };
			memory::call<void>( set_angles, chicken_entity, &angles );
			memory::call<void>( set_origin, chicken_entity, &spot );

			this->m_follower_model = model;
			this->m_follower_stage = -1;
			this->m_follower_published.store( this->m_follower_handle );
			this->m_follower_last_ms = now;
			this->m_follower_last_pos[ 0 ] = spot.x;
			this->m_follower_last_pos[ 1 ] = spot.y;
			this->m_follower_last_pos[ 2 ] = spot.z;
			this->m_follower_has_last = true;
			this->m_follower_vz = 0.0f;
			this->m_follower_wander_at_ms = now + 4000;
		}

		const auto node = chicken_detail::scene_node( chicken_entity );
		if ( !node )
		{
			return;
		}

		const auto dt = std::clamp( static_cast< float >( now - this->m_follower_last_ms ) / 1000.0f, 0.0f, 0.1f );
		this->m_follower_last_ms = now;

		if ( this->m_follower_stage != stage || this->m_follower_scale != scale )
		{
			memory::call<void>( set_scale, chicken_entity, scale );
			this->m_follower_stage = stage;
			this->m_follower_scale = scale;
		}

		const auto filter = chicken_detail::follower_filter( chicken_entity, pawn );

		math::vector3 pos = this->m_follower_has_last
			? math::vector3{ this->m_follower_last_pos[ 0 ], this->m_follower_last_pos[ 1 ], this->m_follower_last_pos[ 2 ] }
			: memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ).value_or( player );
		if ( !chicken_detail::finite3( pos ) )
		{
			pos = safe_point( );
		}

		// Reaparece em `to`. Se `to` e um ponto do rastro, o que vem antes dele
		// ja foi "andado"; se nao e (atras da camera), o rastro todo sai.
		const auto teleport = [ & ]( const math::vector3& to )
			{
				pos = to;
				this->m_follower_vz = 0.0f;
				this->m_follower_air_ms = 0;
				this->m_follower_progress_ms = 0;
				this->m_follower_wandering = false;

				for ( std::size_t i = 0; i < this->m_trail.size( ); ++i )
				{
					if ( this->m_trail[ i ].x == to.x && this->m_trail[ i ].y == to.y )
					{
						this->m_trail.erase( this->m_trail.begin( ), this->m_trail.begin( ) + static_cast< std::ptrdiff_t >( i ) );
						return;
					}
				}

				this->m_trail.clear( );
			};

		if ( player_jumped )
		{
			teleport( safe_point( ) );
		}

		// ── caminho ate o jogador ───────────────────────────────────────────
		// Rastro ja percorrido sai da frente.
		while ( !this->m_trail.empty( ) && dist2d( pos.x, pos.y, this->m_trail.front( ).x, this->m_trail.front( ).y ) < 20.0f
			&& std::fabsf( pos.z - this->m_trail.front( ).z ) < 32.0f )
		{
			this->m_trail.pop_front( );
		}

		// A cada 150 ms: ve o jogador em linha reta? Senao, corta caminho pro
		// ponto do rastro mais adiante que ainda enxerga (olha ate 12 pontos).
		if ( now - this->m_follower_lookahead_ms > 150 )
		{
			this->m_follower_lookahead_ms = now;
			this->m_follower_direct = std::fabsf( player.z - pos.z ) < 40.0f && chicken_detail::hull_clear( pos, player, hull, filter, pawn );

			if ( this->m_follower_direct )
			{
				this->m_trail.clear( );
			}
			else
			{
				const auto last = std::min( static_cast< int >( this->m_trail.size( ) ) - 1, 12 );
				for ( auto i = last; i >= 1; --i )
				{
					const auto& c = this->m_trail[ i ];
					if ( std::fabsf( c.z - pos.z ) < 24.0f && chicken_detail::hull_clear( pos, { c.x, c.y, c.z }, hull, filter, pawn ) )
					{
						this->m_trail.erase( this->m_trail.begin( ), this->m_trail.begin( ) + i );
						break;
					}
				}
			}
		}

		math::vector3 goal = player;
		if ( !this->m_follower_direct && !this->m_trail.empty( ) )
		{
			goal = { this->m_trail.front( ).x, this->m_trail.front( ).y, this->m_trail.front( ).z };
		}

		// Distancia ANDANDO ate o jogador (pelo rastro), nao em linha reta.
		auto path = dist2d( pos.x, pos.y, goal.x, goal.y );
		if ( !this->m_follower_direct && !this->m_trail.empty( ) )
		{
			for ( std::size_t i = 1; i < this->m_trail.size( ); ++i )
			{
				path += dist2d( this->m_trail[ i - 1 ].x, this->m_trail[ i - 1 ].y, this->m_trail[ i ].x, this->m_trail[ i ].y );
			}

			path += dist2d( this->m_trail.back( ).x, this->m_trail.back( ).y, player.x, player.y );
		}

		// Longe demais, andar errado ou caiu do mapa: reaparece no rastro atras de voce.
		if ( path > 2000.0f || std::fabsf( player.z - pos.z ) > 400.0f )
		{
			teleport( safe_point( ) );
			path = 0.0f;
			goal = pos;
		}

		// ── racao ───────────────────────────────────────────────────────────
		const auto food = !this->m_food_in_menu ? chicken_detail::resolve( this->m_food_handle ) : 0;
		const math::vector3 food_pos{ this->m_food_pos.x, this->m_food_pos.y, this->m_food_pos.z };
		const auto food_dist = food ? dist2d( pos.x, pos.y, food_pos.x, food_pos.y ) : 0.0f;
		// Voce longe da racao (> 1500u de caminho): o pet esquece e vem atras.
		auto going_to_food = food && this->m_food_full && food_dist < 1500.0f && path < 1500.0f && std::fabsf( food_pos.z - pos.z ) < 200.0f;
		auto eating = false;

		if ( this->m_food_eat_until_ms )
		{
			if ( !going_to_food || now >= this->m_food_eat_until_ms )
			{
				// Terminou de comer: o comedouro fica vazio.
				if ( going_to_food )
				{
					this->m_food_full = false;
					this->set_food_empty( );
					this->set_food_status( "your pet ate it all" );
				}

				this->m_food_eat_until_ms = 0;
				going_to_food = false;
			}
			else
			{
				eating = true;
			}
		}

		// ── decide pra onde ir ──────────────────────────────────────────────
		constexpr auto walk_speed = 70.0f;
		constexpr auto run_speed = 170.0f;
		math::vector3 target = goal;
		auto wants_move = false;
		auto speed = 0.0f;

		if ( eating )
		{
			wants_move = false;
		}
		else if ( going_to_food )
		{
			// Para do lado do comedouro, nao em cima.
			const auto away_x = food_dist > 0.1f ? ( pos.x - food_pos.x ) / food_dist : 1.0f;
			const auto away_y = food_dist > 0.1f ? ( pos.y - food_pos.y ) / food_dist : 0.0f;
			target = { food_pos.x + away_x * 14.0f, food_pos.y + away_y * 14.0f, food_pos.z };
			wants_move = food_dist > 18.0f;
			speed = food_dist > 200.0f ? run_speed : walk_speed;

			if ( !wants_move )
			{
				this->m_food_eat_until_ms = now + static_cast< long long >( std::clamp( cfg.eat_time.value, 1.0f, 60.0f ) * 1000.0f );
				this->set_food_status( "your pet is eating" );
				eating = true;
			}
		}
		else
		{
			// Histerese: comeca a andar com 40u de folga, para na distancia.
			wants_move = this->m_follower_moving ? path > follow_units : path > follow_units + 40.0f;
			if ( wants_move )
			{
				this->m_follower_wandering = false;
				// Muito pra tras: corre mais que voce pra alcancar (desliza um pouco).
				speed = path > follow_units + 600.0f ? 300.0f : path > follow_units + 180.0f ? run_speed : walk_speed;
			}
			else
			{
				if ( this->m_follower_moving && !this->m_follower_wandering )
				{
					this->m_follower_wander_at_ms = now + 4000 + static_cast< long long >( chicken_detail::random01( ) * 5000.0f );
				}

				// Parado perto de voce: de vez em quando da uma volta.
				if ( !cfg.stay_put.value && !this->m_follower_wandering && now >= this->m_follower_wander_at_ms )
				{
					this->m_follower_wander_at_ms = now + 4000 + static_cast< long long >( chicken_detail::random01( ) * 5000.0f );

					const auto angle = chicken_detail::random01( ) * 6.2831853f;
					const auto radius = follow_units * ( 0.5f + chicken_detail::random01( ) * 0.6f );
					math::vector3 spot{ player.x + std::cosf( angle ) * radius, player.y + std::sinf( angle ) * radius, pos.z };

					auto ground_z = 0.0f;
					if ( chicken_detail::find_ground( spot, 24.0f, filter, ground_z ) == 1 && std::fabsf( ground_z - pos.z ) < 16.0f )
					{
						spot.z = ground_z;
						if ( chicken_detail::hull_clear( pos, spot, hull, filter, pawn ) )
						{
							this->m_follower_wander = { spot.x, spot.y, spot.z };
							this->m_follower_wandering = true;
							this->m_follower_wander_until_ms = now + 5000;
						}
					}
				}

				if ( this->m_follower_wandering )
				{
					target = { this->m_follower_wander.x, this->m_follower_wander.y, this->m_follower_wander.z };
					if ( dist2d( pos.x, pos.y, target.x, target.y ) < 10.0f || now > this->m_follower_wander_until_ms )
					{
						this->m_follower_wandering = false;
					}
					else
					{
						wants_move = true;
						speed = walk_speed * 0.7f;
					}
				}
			}
		}

		// ── movimento com colisao ───────────────────────────────────────────
		auto move_x = 0.0f;
		auto move_y = 0.0f;
		if ( wants_move && dt > 0.0f )
		{
			const auto to_target = dist2d( pos.x, pos.y, target.x, target.y );
			if ( to_target > 0.5f )
			{
				move_x = ( target.x - pos.x ) / to_target;
				move_y = ( target.y - pos.y ) / to_target;
				const auto step = std::min( speed * dt, to_target );
				const math::vector3 desired{ pos.x + move_x * step, pos.y + move_y * step, pos.z };

				auto blocked = false;
				const auto moved = chicken_detail::sweep( pos, desired, hull, filter, pawn, blocked );

				// Caixote/degrau alto que o jogador subiu pulando: o frango "pula" junto.
				const auto can_hop = blocked && target.z > pos.z + hull.lift - 2.0f && target.z - pos.z < 80.0f && to_target < 80.0f;
				const math::vector3 hop{ pos.x, pos.y, target.z + 1.0f };
				if ( can_hop && chicken_detail::hull_clear( hop, { desired.x, desired.y, hop.z }, hull, filter, pawn ) )
				{
					pos = { desired.x, desired.y, hop.z };
					this->m_follower_air_ms = now;
				}
				else
				{
					pos = moved;
				}
			}
		}

		// ── chao / gravidade ────────────────────────────────────────────────
		auto falling = false;
		{
			auto ground_z = 0.0f;
			const auto ground = chicken_detail::find_ground( pos, hull.lift, filter, ground_z );
			if ( ground == 1 && ground_z >= pos.z - 1.0f )
			{
				// Chao (ou degrau de ate `lift`) embaixo: gruda.
				pos.z = ground_z;
				this->m_follower_vz = 0.0f;
			}
			else if ( ground != -1 )
			{
				// Beirada: cai com gravidade em vez de teleportar pro andar de baixo.
				this->m_follower_vz = std::max( this->m_follower_vz - 800.0f * dt, -1200.0f );
				pos.z += this->m_follower_vz * dt;
				if ( ground == 1 && pos.z <= ground_z )
				{
					pos.z = ground_z;
					this->m_follower_vz = 0.0f;
				}
				else
				{
					falling = true;
				}
			}
		}

		if ( falling )
		{
			if ( !this->m_follower_air_ms )
			{
				this->m_follower_air_ms = now;
			}
		}
		else if ( this->m_follower_air_ms && now - this->m_follower_air_ms > 250 )
		{
			this->m_follower_air_ms = 0;
		}

		// ── anti-preso ──────────────────────────────────────────────────────
		// Quer andar mas nao saiu do lugar em 2 s.
		if ( wants_move )
		{
			const auto& ref = this->m_follower_progress_pos;
			if ( !this->m_follower_progress_ms || dist2d( pos.x, pos.y, ref.x, ref.y ) > 24.0f || std::fabsf( pos.z - ref.z ) > 16.0f )
			{
				this->m_follower_progress_ms = now;
				this->m_follower_progress_pos = { pos.x, pos.y, pos.z };
			}
			else if ( now - this->m_follower_progress_ms > 2000 )
			{
				if ( this->m_follower_wandering )
				{
					this->m_follower_wandering = false;
				}
				else if ( going_to_food )
				{
					// Comedouro inalcancavel: desiste dele.
					this->m_food_full = false;
					this->set_food_status( "pet can't reach the food" );
				}
				else
				{
					teleport( safe_point( ) );
				}

				this->m_follower_progress_ms = 0;
			}
		}
		else
		{
			this->m_follower_progress_ms = 0;
		}

		memory::call<void>( set_origin, chicken_entity, &pos );
		this->m_follower_last_pos[ 0 ] = pos.x;
		this->m_follower_last_pos[ 1 ] = pos.y;
		this->m_follower_last_pos[ 2 ] = pos.z;
		this->m_follower_has_last = chicken_detail::finite3( pos );

		this->m_follower_moving = wants_move;
		this->m_follower_busy = wants_move || eating || this->m_follower_air_ms != 0;

		// ── animacao ────────────────────────────────────────────────────────
		// SetActivity so quando muda: repetir a mesma acao reinicia o clipe.
		const auto activity_off = chicken_detail::activity_offset( set_activity );
		const auto current = activity_off ? memory::safe_read<int>( chicken_entity + activity_off ).value_or( -1 ) : -1;
		auto wanted = current;
		if ( this->m_follower_air_ms ) wanted = 4;                 // glide
		else if ( eating ) wanted = 9;                             // feed
		else if ( wants_move ) wanted = speed >= 140.0f ? 3 : 2;   // run / walk
		else if ( current == 2 || current == 3 || current == 4 || current == 9 )
		{
			// Parou: idle, e o jogo volta a sortear (sentar, dormir...).
			wanted = 0;
		}

		// Parado com "force animation" ligado: quem manda e o update_animation.
		if ( activity_off && wanted != current && wanted >= 0 && ( this->m_follower_busy || !cfg.animation.value ) )
		{
			memory::call<void>( set_activity, chicken_entity, wanted, -1 );
		}

		// Vira pra onde anda (ou pro comedouro enquanto come).
		auto face_x = move_x;
		auto face_y = move_y;
		if ( eating )
		{
			face_x = food_pos.x - pos.x;
			face_y = food_pos.y - pos.y;
		}

		if ( face_x * face_x + face_y * face_y > 0.0001f )
		{
			const auto angles_now = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_angAbsRotation"_hash ) ).value_or( math::vector3{} );
			const auto target_yaw = std::atan2f( face_y, face_x ) * 57.2957795f;
			auto delta = std::remainderf( target_yaw - angles_now.y, 360.0f );
			const auto turn = 540.0f * dt;
			delta = std::clamp( delta, -turn, turn );
			const math::vector3 angles{ 0.0f, std::remainderf( angles_now.y + delta, 360.0f ), 0.0f };
			if ( std::isfinite( angles.y ) )
			{
				memory::call<void>( set_angles, chicken_entity, &angles );
			}
		}

		// Fase no graph: o PushGraphState empurra "adulto" (sem item) a cada acao.
		if ( set_life_stage )
		{
			if ( const auto ctrl = memory::safe_read<std::uintptr_t>( chicken_entity + 0x1130 ).value_or( 0 ) )
			{
				memory::call<void>( set_life_stage, ctrl, stage );
			}
		}
	}

	// ── racao ───────────────────────────────────────────────────────────────

	bool chicken::place_food( std::uintptr_t prop ) const
	{
		const auto set_origin = PATTERN( patterns::entity_set_abs_origin );
		const auto set_angles = PATTERN( patterns::entity_set_abs_angles );
		const auto set_scale = PATTERN( patterns::entity_set_abs_scale );
		if ( !prop || !set_origin || !set_angles )
		{
			return false;
		}

		const math::vector3 origin{ this->m_food_pos.x, this->m_food_pos.y, this->m_food_pos.z };
		const math::vector3 angles{ 0.0f, this->m_food_yaw, 0.0f };
		memory::call<void>( set_origin, prop, &origin );
		memory::call<void>( set_angles, prop, &angles );
		if ( set_scale && std::fabsf( this->m_food_scale - 1.0f ) > 0.001f )
		{
			memory::call<void>( set_scale, prop, this->m_food_scale );
		}

		return true;
	}

	void chicken::remove_food( )
	{
		chicken_detail::remove_prop( this->m_food_handle );
		this->m_food_in_menu = false;
		this->m_food_menu_chicken = chicken_detail::k_invalid_handle;
		this->m_food_full = false;
		this->m_food_eat_until_ms = 0;
	}

	// Comedouro comido: troca pelo mesmo com a sequencia "empty" do .vmdl.
	void chicken::set_food_empty( )
	{
		const auto old = chicken_detail::resolve( this->m_food_handle );
		if ( !old )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		const auto source = this->m_food_in_menu ? chicken_detail::resolve( this->m_food_menu_chicken ) : local.pawn;
		if ( !source )
		{
			return;
		}

		auto handle = chicken_detail::spawn_client_entity( source, "prop_dynamic", chicken_detail::k_feed_model, nullptr,
			{ { "solid", "0" }, { "DefaultAnim", "empty" } } );
		const auto prop = chicken_detail::resolve( handle );
		if ( !prop || !this->place_food( prop ) )
		{
			chicken_detail::remove_prop( handle );
			return;
		}

		chicken_detail::remove_prop( this->m_food_handle );
		this->m_food_handle = handle;
	}

	void chicken::process_food_request( )
	{
		const auto request = static_cast< food_action >( this->m_food_request.exchange( 0 ) );
		if ( request == food_action::none )
		{
			return;
		}

		this->remove_food( );
		if ( request == food_action::remove )
		{
			this->set_food_status( "food removed" );
			return;
		}

		const auto& cfg = settings::g_misc.m_chicken;
		const auto now = chicken_detail::now_ms( );
		const auto local = systems::g_local.get( );
		const auto pawn = local.is_alive ? local.pawn : 0;
		const auto abs_origin = SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash );

		const auto spawn_feeder = [ & ]( std::uintptr_t source ) -> bool
			{
				// solid 0: prop client-only com colisao travaria a predicao do jogador.
				this->m_food_handle = chicken_detail::spawn_client_entity( source, "prop_dynamic", chicken_detail::k_feed_model, nullptr,
					{ { "solid", "0" }, { "DefaultAnim", "full" } } );
				const auto prop = chicken_detail::resolve( this->m_food_handle );
				if ( !prop || !this->place_food( prop ) )
				{
					chicken_detail::remove_prop( this->m_food_handle );
					this->set_food_status( "couldn't spawn the food" );
					return false;
				}

				this->m_food_full = true;
				return true;
			};

		// Em partida: no chao, um pouco a frente de voce, virado pra voce.
		if ( pawn )
		{
			const auto node = chicken_detail::scene_node( pawn );
			const auto player = node ? memory::safe_read<math::vector3>( node + abs_origin ).value_or( math::vector3{} ) : math::vector3{};
			if ( !node || !chicken_detail::finite3( player ) )
			{
				this->set_food_status( "couldn't spawn the food" );
				return;
			}

			const auto yaw = systems::g_view.angles( ).y;
			const auto rad = yaw * 0.0174532925f;
			math::vector3 spot{ player.x + std::cosf( rad ) * 64.0f, player.y + std::sinf( rad ) * 64.0f, player.z };

			// Encostado na parede: nao deixa a racao cair do outro lado.
			const auto hull = chicken_detail::follower_hull( 1.0f );
			const math::vector3 start{ player.x, player.y, player.z + hull.lift };
			const math::vector3 end{ spot.x, spot.y, player.z + hull.lift };
			const auto trace = systems::g_tracing.trace_hull( start, end, hull.mins, hull.maxs, pawn );
			if ( !trace.all_solid && trace.fraction < 1.0f && chicken_detail::finite3( trace.end_pos ) )
			{
				spot.x = trace.end_pos.x;
				spot.y = trace.end_pos.y;
			}

			const auto filter = systems::g_tracing.make_filter( pawn, 0x1c3003, 4 );
			auto ground_z = 0.0f;
			if ( chicken_detail::find_ground( spot, hull.lift, filter, ground_z ) == 1 )
			{
				spot.z = ground_z;
			}

			this->m_food_pos = { spot.x, spot.y, spot.z };
			this->m_food_yaw = std::remainderf( yaw + 180.0f, 360.0f );
			this->m_food_scale = 1.0f;
			this->m_food_in_menu = false;
			if ( spawn_feeder( pawn ) )
			{
				this->set_food_status( cfg.follower.value ? "food dropped - your pet is coming"
					: "food dropped - turn on 'pet follows me' and your pet eats it" );
			}

			return;
		}

		// Menu principal: do lado do pet do painel (mesmo spawn group dele, como
		// os chapeus do photobooth), e ele come na hora.
		std::uintptr_t pet{};
		for ( const auto& cached : systems::g_entities.get_by_type( systems::entities::type::chicken ) )
		{
			if ( is_preview( cached.ptr ) && chicken_detail::scene_node( cached.ptr ) )
			{
				pet = cached.ptr;
				break;
			}
		}

		if ( !pet )
		{
			this->set_food_status( "no pet on screen - use 'add & equip' first" );
			return;
		}

		const auto node = chicken_detail::scene_node( pet );
		const auto origin = memory::safe_read<math::vector3>( node + abs_origin ).value_or( math::vector3{} );
		const auto angles = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_angAbsRotation"_hash ) ).value_or( math::vector3{} );
		const auto abs_scale_offset = SCHEMA( "CGameSceneNode", "m_flAbsScale"_hash );
		auto pet_scale = abs_scale_offset ? memory::safe_read<float>( node + abs_scale_offset ).value_or( 1.0f ) : 1.0f;
		if ( !std::isfinite( pet_scale ) || pet_scale <= 0.01f )
		{
			pet_scale = 1.0f;
		}

		if ( !chicken_detail::finite3( origin ) || !std::isfinite( angles.y ) )
		{
			this->set_food_status( "couldn't spawn the food" );
			return;
		}

		// Na frente do bico: a animacao de comer bica o chao logo a frente.
		const auto rad = angles.y * 0.0174532925f;
		const auto ahead = 16.0f * pet_scale;
		this->m_food_pos = { origin.x + std::cosf( rad ) * ahead, origin.y + std::sinf( rad ) * ahead, origin.z };
		this->m_food_yaw = std::remainderf( angles.y + 180.0f, 360.0f );
		this->m_food_scale = pet_scale;
		this->m_food_in_menu = true;
		this->m_food_menu_chicken = chicken_detail::full_handle( pet );

		if ( spawn_feeder( pet ) )
		{
			this->m_food_eat_until_ms = now + static_cast< long long >( std::clamp( cfg.eat_time.value, 1.0f, 60.0f ) * 1000.0f );
			this->set_food_status( "your pet is eating" );
		}
		else
		{
			this->m_food_in_menu = false;
		}
	}

	// Pet do menu principal / photobooth (C_Chicken com m_bIsPreviewModel):
	// raca, cor, acessorios e animacao do style changer valem pra ele tambem.
	// O tamanho fica com o bloco de escala do on_main_thread (m_flAbsScale).
	void chicken::update_previews( )
	{
		const auto& cfg = settings::g_misc.m_chicken;
		const auto now = chicken_detail::now_ms( );
		const auto set_activity = PATTERN( patterns::chicken_set_activity );

		auto food = this->m_food_in_menu ? chicken_detail::resolve( this->m_food_handle ) : 0;
		if ( this->m_food_in_menu && !food )
		{
			// Painel fechou e levou o comedouro junto.
			this->m_food_handle = chicken_detail::k_invalid_handle;
			this->remove_food( );
		}

		std::unordered_map<std::uint32_t, bool> seen{};
		for ( const auto& cached : systems::g_entities.get_by_type( systems::entities::type::chicken ) )
		{
			const auto entity = cached.ptr;
			if ( !is_preview( entity ) )
			{
				continue;
			}

			const auto handle = chicken_detail::full_handle( entity );
			if ( handle == chicken_detail::k_invalid_handle )
			{
				continue;
			}

			auto& st = this->m_preview_states[ handle ];
			if ( st.entity != entity )
			{
				this->release( st, true );
				st = state{};
				st.entity = entity;
			}

			seen[ handle ] = true;

			this->apply_style( entity, st, cfg.style.value );
			this->update_accessories( entity, st, cfg.accessories.value && !cfg.hide_all.value );

			const auto has_graph = memory::safe_read<std::uintptr_t>( entity + 0x1130 ).value_or( 0 ) != 0;
			if ( food && handle == this->m_food_menu_chicken && this->m_food_eat_until_ms )
			{
				if ( now < this->m_food_eat_until_ms )
				{
					if ( set_activity && has_graph )
					{
						memory::call<void>( set_activity, entity, 9, -1 );
					}
				}
				else
				{
					this->m_food_eat_until_ms = 0;
					this->m_food_full = false;
					this->set_food_empty( );
					if ( set_activity && has_graph )
					{
						memory::call<void>( set_activity, entity, 0, -1 );
					}

					this->set_food_status( "your pet ate it all" );
				}

				continue;
			}

			this->update_animation( entity, st, cfg.animation.value );
		}

		for ( auto it = this->m_preview_states.begin( ); it != this->m_preview_states.end( ); )
		{
			if ( !seen.contains( it->first ) )
			{
				this->release( it->second, true );
				it = this->m_preview_states.erase( it );
			}
			else
			{
				++it;
			}
		}

		// O pet saiu da tela: a racao dele sai junto.
		if ( food && !seen.contains( this->m_food_menu_chicken ) )
		{
			this->remove_food( );
		}
	}

	void chicken::on_main_thread( )
	{
		const auto& cfg = settings::g_misc.m_chicken;

		// Tamanho do pet do menu principal/vanity (C_Chicken de preview). Guarda
		// a escala original por handle pra voltar quando o slider volta a 1.
		if ( const auto set_scale = PATTERN( patterns::entity_set_abs_scale ) )
		{
			const auto size = cfg.style.value ? std::clamp( cfg.scale.value, 0.1f, 10.0f ) : 1.0f;
			const auto abs_scale_offset = SCHEMA( "CGameSceneNode", "m_flAbsScale"_hash );
			std::unordered_map<std::uint32_t, float> alive{};

			for ( const auto& cached : systems::g_entities.get_by_type( systems::entities::type::chicken ) )
			{
				if ( !is_preview( cached.ptr ) || !abs_scale_offset )
				{
					continue;
				}

				const auto handle = chicken_detail::full_handle( cached.ptr );
				const auto node = chicken_detail::scene_node( cached.ptr );
				if ( handle == chicken_detail::k_invalid_handle || !node )
				{
					continue;
				}

				const auto current = memory::safe_read<float>( node + abs_scale_offset ).value_or( 1.0f );
				const auto known = this->m_preview_scales.find( handle );
				// Sem registro: a escala atual e a do jogo (fase de vida do pet).
				const auto original = known != this->m_preview_scales.end( ) ? known->second : current;
				alive[ handle ] = original;

				const auto target = original * size;
				if ( std::fabsf( current - target ) > 0.001f && original > 0.0f )
				{
					memory::call<void>( set_scale, cached.ptr, target );
				}
			}

			this->m_preview_scales = std::move( alive );
		}

		// Pet do menu principal + racao (menu ou partida): thread do jogo, sem gate.
		this->update_previews( );
		this->process_food_request( );

		if ( const auto request = this->m_fake_request.exchange( 0 ); request != 0 && !this->m_fake_running )
		{
			const auto stage = std::clamp( cfg.fake_stage.value, 0, 3 );
			const auto breed = fake_breed_index( cfg.breed.value );
			// pet_definitions: 1 ovo, 2 pintinho, 3..5 racas adultas (tambem o frango jovem).
			const auto pet_id = stage == 0 ? 1 : stage == 1 ? 2 : 3 + breed;
			const auto seed = static_cast< std::uint32_t >( std::clamp( cfg.fake_seed.value, 0, 100000 ) );

			this->m_fake_fingerprint = "pet:" + std::to_string( pet_id ) + ":" + std::to_string( stage ) + ":" + std::to_string( seed );
			this->m_fake_running = request;
			this->m_fake_deadline_ms = chicken_detail::now_ms( ) + 8000;

			// Sempre passa pelo equipment: item novo e criado; item ja criado
			// (mesmo fingerprint) e so reequipado no slot 57 pelo caminho nativo.
			const auto fingerprint = this->m_fake_fingerprint;
			auto on_added = [ this, fingerprint ]( std::uint64_t id ) { this->m_fake_ids[ fingerprint ] = id; };
			if ( !changer::equipment::request_pet( pet_id, stage, seed, std::move( on_added ) ) )
			{
				this->set_fake_status( "inventory busy, try again" );
				this->m_fake_running = 0;
				return;
			}

			this->set_fake_status( "adding pet..." );
			return;
		}

		if ( !this->m_fake_running )
		{
			return;
		}

		// Espera o equipment::tick (roda antes de nos no mesmo stage) terminar.
		if ( !changer::equipment::idle( ) )
		{
			if ( chicken_detail::now_ms( ) > this->m_fake_deadline_ms )
			{
				this->set_fake_status( "inventory timeout" );
				this->m_fake_running = 0;
			}

			return;
		}

		const auto it = this->m_fake_ids.find( this->m_fake_fingerprint );
		const auto result = changer::equipment::status( );
		if ( it == this->m_fake_ids.end( ) || !result.starts_with( "Added and equipped" ) )
		{
			// Sem id ou sem equipar: a mensagem do inventario explica.
			this->set_fake_status( result );
			this->m_fake_running = 0;
			return;
		}

		const auto id = std::to_string( it->second );
		auto status = std::string{ "pet equipped (local, id " } + id + ")";

		if ( this->m_fake_running == static_cast< int >( fake_action::animate ) )
		{
			const auto stage = std::clamp( cfg.fake_stage.value, 0, 3 );
			if ( stage == 0 )
			{
				status += " - egg has no growth animation, pick chick/pullet/hen";
			}
			else
			{
				// O popup do jogo le o "upgrade level" do item: 1 choca o ovo,
				// 2 vira frango jovem, 3 vira galinha. Titulo/texto do proprio jogo.
				const auto popup = "UiToolkitAPI.ShowCustomLayoutPopupParameters('','file://{resources}/layout/popups/popup_pet_event.xml',"
					"'pet_id=" + id + "&title=#pet_upgrade_notification_title&msg=#pet_upgrade_notification_msg');";
				status += features::preview::run_panorama_script( popup.c_str( ) ) ? " - playing animation" : " - popup failed";
			}
		}

		this->set_fake_status( std::move( status ) );
		this->m_fake_running = 0;
	}

	void chicken::on_level_shutdown( )
	{
		for ( auto& [handle, st] : this->m_states )
		{
			this->release( st, false );
		}

		this->m_states.clear( );
		chicken_detail::g_precached.clear( );

		// O seguidor esta no spawn group do mapa: morre junto, so esquecer.
		this->m_follower_handle = chicken_detail::k_invalid_handle;
		this->m_follower_has_last = false;
		this->m_follower_busy = false;
		this->m_follower_moving = false;
		this->m_follower_wandering = false;
		this->m_follower_air_ms = 0;
		this->m_follower_published.store( chicken_detail::k_invalid_handle );
		this->m_follower_model.clear( );
		this->m_follower_stage = -1;
		this->m_trail.clear( );
		this->m_trail_has_player = false;

		// Racao do mapa morre com ele. A do menu (painel) e de outro spawn group
		// e os states do pet do menu ficam: os handles tem serial, o tick confere.
		if ( !this->m_food_in_menu )
		{
			this->m_food_handle = chicken_detail::k_invalid_handle;
			this->m_food_full = false;
			this->m_food_eat_until_ms = 0;
		}
	}

} // namespace features::misc
